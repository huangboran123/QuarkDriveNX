"""Read-only bridge application. Its request logic can be tested without a listening socket."""

from dataclasses import asdict, dataclass
from pathlib import Path
from urllib.parse import parse_qs, quote, urlsplit
import concurrent.futures
import ipaddress
import json
import mimetypes
import re
import secrets
import shutil
import tempfile
import threading
import time

from quark_cli import BridgeError, check_fid, regular_inside

MAX_FILE = 4 * 1024**3 - 1
PAGE_SIZE = 14
RANGE = re.compile(r"bytes=(\d{0,19})-(\d{0,19})\Z", re.ASCII)
JOB_ID = re.compile(r"/v1/jobs/([a-f0-9]{24})(/file)?\Z")
MEDIA_PATH = re.compile(r"/media/([a-f0-9]{40})/[A-Za-z0-9._%~-]{1,160}\Z")
LOCAL_RANGES = tuple(ipaddress.ip_network(x) for x in (
    "127.0.0.0/8", "10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16"
))


def local_ipv4(ip):
    try:
        addr = ipaddress.IPv4Address(ip)
        return str(addr) == ip and any(addr in cidr for cidr in LOCAL_RANGES)
    except (TypeError, ValueError):
        return False


def auth_url(value):
    if not isinstance(value, str) or not 18 <= len(value) <= 756 or any(
            not 33 <= ord(char) <= 126 for char in value) or "\\" in value:
        raise BridgeError("qr_invalid", "仅接受官方 CLI 本次输出的 HTTPS 授权链接。")
    try:
        u = urlsplit(value)
        host = u.hostname or ""
        if u.scheme != "https" or not (host == "quark.cn" or host.endswith(".quark.cn")) or \
                u.username is not None or u.password is not None or u.port not in (None, 443) or \
                not u.path.startswith("/") or u.fragment:
            raise ValueError("non-official URL")
        keys = {key.lower() for key in parse_qs(u.query, keep_blank_values=True, max_num_fields=80)}
        if keys & {"code", "agent_auth_code", "access_token", "refresh_token", "token"}:
            raise ValueError("callback is not an authorization page")
    except ValueError as error:
        raise BridgeError("qr_invalid", "授权链接必须是夸克官方 HTTPS 地址。") from error
    return value


def http_range(text, size):
    """Return (status, start, length) for one RFC-style byte range."""
    if text is None:
        return 200, 0, size
    match = RANGE.fullmatch(text)
    if not match or size == 0:
        return 416, 0, 0
    begin, end = match.groups()
    if not begin:
        if not end or int(end) <= 0:
            return 416, 0, 0
        amount = min(int(end), size)
        return 206, size - amount, amount
    at = int(begin)
    until = min(int(end), size - 1) if end else size - 1
    if at > until:
        return 416, 0, 0
    return 206, at, until - at + 1


@dataclass
class FileSlice:
    source: Path
    offset: int
    length: int
    release: object


@dataclass
class Reply:
    status: int
    headers: dict
    body: bytes | FileSlice


def json_reply(status, data):
    raw = json.dumps(data, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    return Reply(status, {"Content-Type": "application/json; charset=utf-8",
                          "Content-Length": str(len(raw)), "Cache-Control": "no-store"}, raw)


@dataclass
class Job:
    id: str
    ip: str
    entry: object
    mode: str
    deadline: float
    phase: str = "preparing"
    source: Path | None = None
    folder: Path | None = None
    length: int = 0
    code: str = ""
    message: str = ""
    media: str = ""
    readers: int = 0


class Service:
    def __init__(self, cli, root, bind, key, media_port=None, clock=time.monotonic):
        self.cli = cli
        self.root = root.resolve(strict=True)
        self.staging = tempfile.TemporaryDirectory(prefix="downloads-", dir=self.root)
        self.stage_root = Path(self.staging.name).resolve(strict=True)
        self.bind = bind
        self.key = key
        self.media_port = media_port
        self.clock = clock
        self.lock = threading.RLock()
        self.slots = threading.BoundedSemaphore(4)
        self.pool = concurrent.futures.ThreadPoolExecutor(max_workers=1, thread_name_prefix="quark-job")
        self.jobs = {}
        self.qr = None

    def _clear_folder(self, job):
        folder = job.folder
        if not folder or job.readers or job.phase in ("preparing", "canceling"):
            return
        if folder.parent != self.stage_root or folder.is_symlink() or folder.resolve() != folder:
            return
        try:
            shutil.rmtree(folder)
        except FileNotFoundError:
            pass
        except OSError:
            return
        job.folder = None
        job.source = None

    def _prune(self):
        now = self.clock()
        if self.qr and self.qr[1] <= now:
            self.qr = None
        for job in list(self.jobs.values()):
            if job.deadline <= now and job.phase not in ("preparing", "canceling"):
                self._clear_folder(job)
                if not job.folder:
                    del self.jobs[job.id]

    def close(self):
        # Called only after manual shutdown. A running official CLI operation retains its time limit.
        self.pool.shutdown(wait=True)
        self.qr = None
        self.staging.cleanup()

    def _prepare(self, job):
        try:
            with self.lock:
                if job.phase == "canceling":
                    job.phase = "canceled"
                    return
            job.folder = Path(tempfile.mkdtemp(prefix="q-", dir=self.stage_root)).resolve(strict=True)
            path = self.cli.download(job.folder, job.entry)
            path = regular_inside(job.folder, path, MAX_FILE)
            size = path.stat().st_size
            if job.entry.size is not None and size != job.entry.size:
                raise BridgeError("size_mismatch", "缓存大小与目录记录不一致，没有发布文件。", 502)
            with self.lock:
                if job.phase == "canceling":
                    job.phase = "canceled"
                    self._clear_folder(job)
                    return
                job.source = path
                job.length = size
                job.phase = "ready"
                job.deadline = self.clock() + (4 * 3600 if job.mode == "play" else 30 * 60)
                if job.mode == "play":
                    job.media = secrets.token_hex(20)
        except Exception as error:
            with self.lock:
                if job.phase == "canceling":
                    job.phase = "canceled"
                else:
                    job.phase = "failed"
                    job.code = error.kind if isinstance(error, BridgeError) else "io_error"
                    job.message = str(error) if isinstance(error, BridgeError) else "电脑端无法准备此文件。"
                job.deadline = self.clock() + 120
                self._clear_folder(job)

    def _start_job(self, body, ip):
        if not isinstance(body, dict) or set(body) != {"parent", "fid", "mode"}:
            raise BridgeError("bad_request", "下载请求的格式无效。")
        parent, fid = check_fid(body["parent"]), check_fid(body["fid"])
        mode = body["mode"]
        if mode not in ("download", "play"):
            raise BridgeError("bad_request", "不支持此任务类型。")
        rows = self.cli.browse(parent)
        entry = next((row for row in rows if row.fid == fid and not row.folder), None)
        if not entry:
            raise BridgeError("not_found", "目录中未找到此文件，请刷新后重试。", 404)
        if mode == "play" and (not self.media_port or not entry.playable):
            raise BridgeError("play_disabled", "电脑未开启播放入口，或此文件不在影音格式清单中。", 422)
        if entry.size is None:
            raise BridgeError("unknown_size", "目录未提供文件大小，为保护 SD 卡不下载此项目。", 422)
        if entry.size > MAX_FILE:
            raise BridgeError("file_limit", "本版单文件须小于 4 GiB，兼容 FAT32。", 422)
        if shutil.disk_usage(self.stage_root).free < entry.size + 32 * 1024**2:
            raise BridgeError("pc_space", "电脑端缓存磁盘的剩余空间不足。", 507)
        with self.lock:
            self._prune()
            if any(j.phase in ("preparing", "canceling") for j in self.jobs.values()):
                raise BridgeError("busy", "电脑仍在处理上一个任务。", 409)
            if len(self.jobs) >= 16:
                raise BridgeError("busy", "缓存任务过多，请等待缓存过期或重启桥接。", 409)
            cached_bytes = sum(j.length for j in self.jobs.values() if j.source)
            if cached_bytes + entry.size > 8 * 1024**3:
                raise BridgeError("cache_limit", "电脑桥接的缓存用量已达上限。", 507)
            job = Job(secrets.token_hex(12), ip, entry, mode, self.clock() + 20 * 60)
            self.jobs[job.id] = job
            self.pool.submit(self._prepare, job)
            return json_reply(202, {"id": job.id})

    def _job_data(self, job):
        result = {"phase": job.phase}
        if job.phase == "ready":
            result.update(name=job.entry.name, size=job.length)
            if job.media:
                ext = Path(job.entry.name).suffix.lower()
                result["media_url"] = f"http://{self.bind}:{self.media_port}/media/{job.media}/video{quote(ext)}"
        if job.phase == "failed":
            result.update(error=job.code, message=job.message)
        return result

    def _file(self, job, range_value, media=False):
        if job.phase != "ready" or not job.source:
            raise BridgeError("file_not_ready", "文件尚不可读。", 409)
        if job.deadline <= self.clock():
            raise BridgeError("not_found", "缓存已过期。", 404)
        path = regular_inside(job.folder, job.source, MAX_FILE)
        if path.stat().st_size != job.length:
            raise BridgeError("size_mismatch", "电脑缓存发生变化，停止传输。", 409)
        status, offset, length = http_range(range_value, job.length)
        headers = {"Content-Length": str(length), "Accept-Ranges": "bytes",
                   "Cache-Control": "private, no-store", "X-Content-Type-Options": "nosniff",
                   "Content-Type": (mimetypes.guess_type(job.entry.name)[0] or "application/octet-stream")
                   if media else "application/octet-stream"}
        if status == 416:
            headers["Content-Range"] = f"bytes */{job.length}"
            return Reply(416, headers, b"")
        if status == 206:
            headers["Content-Range"] = f"bytes {offset}-{offset + length - 1}/{job.length}"
        job.readers += 1
        def release():
            with self.lock:
                job.readers -= 1
                if job.phase == "canceled" or job.deadline <= self.clock():
                    self._clear_folder(job)
        return Reply(status, headers, FileSlice(path, offset, length, release))

    def serve(self, method, path, headers, body, peer, media=False):
        try:
            if not local_ipv4(peer):
                raise BridgeError("forbidden", "只接受内网访问。", 403)
            uri = urlsplit(path)
            if uri.scheme or uri.netloc or uri.fragment:
                raise BridgeError("bad_request", "请求地址无效。")
            with self.lock:
                self._prune()
            if media:
                if method not in ("GET", "HEAD") or uri.query:
                    raise BridgeError("not_found", "播放地址无效或已过期。", 404)
                find = MEDIA_PATH.fullmatch(uri.path)
                with self.lock:
                    job = next((j for j in self.jobs.values() if find and j.media and
                                secrets.compare_digest(j.media, find[1]) and j.ip == peer and
                                j.phase == "ready"), None)
                    if not job:
                        raise BridgeError("not_found", "播放地址无效或已过期。", 404)
                    return self._file(job, headers.get("Range"), media=True)
            auth = headers.get("Authorization", "")
            # compare_digest(str, str) requires ASCII; no exception text is exposed.
            if not auth.isascii() or not secrets.compare_digest(auth, "Bearer " + self.key):
                raise BridgeError("pairing", "桥接配对不匹配，请重新复制电脑生成的配置。", 401)
            if method == "GET" and uri.path == "/v1/hello" and not uri.query:
                return json_reply(200, {"protocol": 1, "playback": self.media_port is not None})
            if method == "GET" and uri.path == "/v1/list":
                query = parse_qs(uri.query, keep_blank_values=True, max_num_fields=3)
                if set(query) - {"parent", "page", "refresh"} or any(len(v) != 1 for v in query.values()):
                    raise BridgeError("bad_request", "目录分页参数无效。")
                parent = check_fid(query.get("parent", ["0"])[0])
                page_arg = query.get("page", ["0"])[0]
                refresh = query.get("refresh", ["0"])[0]
                if not re.fullmatch(r"[0-9]{1,4}", page_arg) or refresh not in ("0", "1"):
                    raise BridgeError("bad_request", "目录分页参数无效。")
                if not self.slots.acquire(blocking=False):
                    raise BridgeError("busy", "目录查询较多，请稍后刷新。", 429)
                try:
                    rows = self.cli.browse(parent, refresh == "1")
                finally:
                    self.slots.release()
                page = int(page_arg)
                at = page * PAGE_SIZE
                if page and at >= len(rows):
                    raise BridgeError("page_end", "目录项目已变化，请刷新当前目录。", 409)
                return json_reply(200, {"items": [asdict(e) for e in rows[at:at + PAGE_SIZE]],
                                       "page": page, "total": len(rows), "more": at + PAGE_SIZE < len(rows),
                                       "playback": self.media_port is not None})
            if not uri.query and method == "POST" and uri.path == "/v1/jobs":
                return self._start_job(body, peer)
            if match := JOB_ID.fullmatch(uri.path):
                with self.lock:
                    job = self.jobs.get(match[1])
                    if uri.query or not job or job.ip != peer:
                        raise BridgeError("not_found", "任务不存在或已经过期。", 404)
                    if match[2] and method in ("GET", "HEAD"):
                        return self._file(job, headers.get("Range"))
                    if not match[2] and method == "GET":
                        return json_reply(200, self._job_data(job))
                    if not match[2] and method == "DELETE":
                        job.phase = "canceling" if job.phase == "preparing" else (
                            "canceling" if job.phase == "canceling" else "canceled")
                        job.deadline = self.clock() + 120
                        self._clear_folder(job)
                        return json_reply(200, {"phase": job.phase})
            if not uri.query and uri.path == "/v1/qr":
                with self.lock:
                    if method == "GET":
                        return json_reply(200, {"url": self.qr[0] if self.qr else "",
                                               "expires": max(0, int(self.qr[1] - self.clock())) if self.qr else 0})
                    if peer == self.bind and method == "POST":
                        if not isinstance(body, dict) or set(body) != {"url"}:
                            raise BridgeError("bad_request", "授权链接格式无效。")
                        self.qr = (auth_url(body["url"]), self.clock() + 180)
                        return json_reply(200, {"ready": True})
                    if peer == self.bind and method == "DELETE":
                        self.qr = None
                        return json_reply(200, {"ready": False})
            raise BridgeError("not_found", "桥接接口不存在。", 404)
        except BridgeError as error:
            return json_reply(error.status, {"error": error.kind, "message": str(error)})
        except (ValueError, UnicodeError, RecursionError):
            return json_reply(400, {"error": "bad_request", "message": "无法解析请求。"})
        except OSError:
            return json_reply(503, {"error": "io_error", "message": "电脑桥接发生文件或设备错误。"})
