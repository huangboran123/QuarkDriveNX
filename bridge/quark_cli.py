"""Adapter for the documented Quark Drive CLI, not the private drive API."""

from collections import OrderedDict
from dataclasses import dataclass
from pathlib import Path, PurePosixPath
import json
import os
import re
import stat
import subprocess
import tempfile
import threading
import time

FID = re.compile(r"[A-Za-z0-9][A-Za-z0-9_-]{0,127}\Z", re.ASCII)
MAX_ENTRIES = 12000
MAX_ARTIFACT = 24 * 1024 * 1024
MEDIA_EXTS = {".mp4", ".mkv", ".webm", ".mov", ".m4v", ".avi", ".ts", ".mp3", ".m4a", ".flac", ".wav", ".ogg"}


class BridgeError(Exception):
    def __init__(self, kind, message, status=400):
        super().__init__(message)
        self.kind = kind
        self.status = status


def check_fid(value):
    if not isinstance(value, str) or not FID.fullmatch(value):
        raise BridgeError("bad_id", "网盘项目 ID 无效。")
    return value


def json_lines(text):
    """Keep only structured output; never relay raw CLI lines or account fields."""
    for line in text.splitlines():
        if not line.lstrip().startswith("{"):
            continue
        try:
            obj = json.loads(line)
        except (ValueError, RecursionError):
            continue
        if isinstance(obj, dict):
            yield obj


def result_for(stdout, returncode, action):
    result = None
    artifact = None
    for row in json_lines(stdout):
        if row.get("type") == "result":
            if row.get("action") == "not_authenticated" or row.get("code") == -1408:
                raise BridgeError("login_required", "电脑端尚未授权或授权已失效，请运行官方登录。", 401)
            if row.get("action") == action:
                result = row
        if row.get("type") == "artifact" and row.get("action") == action:
            artifact = row
    if result is None or type(result.get("code")) is not int:
        if returncode:
            raise BridgeError("cli_failed", "官方 CLI 未完成操作，请在电脑端检查 CLI 安装和授权。", 502)
        raise BridgeError("cli_protocol", "官方 CLI 没有返回可识别的结果，请核对版本。", 502)
    if action == "login" and result["code"] == -118:
        return {"status": "already_authorized"}, None
    if result["code"] == 23018:
        raise BridgeError("cloud_size", "官方接口拒绝下载此大小的文件，未绕过限制。", 422)
    if returncode or result["code"] != 0:
        raise BridgeError("cli_failed", f"官方 CLI 操作未成功（错误码 {result['code']}）。", 502)
    data = result.get("data")
    if not isinstance(data, dict):
        data = {}
    return data, artifact


@dataclass(frozen=True)
class Entry:
    fid: str
    name: str
    folder: bool
    size: int | None
    playable: bool

    @classmethod
    def read(cls, row):
        if not isinstance(row, dict):
            raise BridgeError("cli_protocol", "目录清单含无效条目。", 502)
        fid = check_fid(row.get("fid"))
        name = row.get("filename")
        file_type = row.get("file_type")
        if not isinstance(name, str) or not name or len(name.encode("utf-8", errors="replace")) > 768:
            raise BridgeError("cli_protocol", "目录清单含无效文件名。", 502)
        if any(ord(c) < 32 or 0xD800 <= ord(c) <= 0xDFFF for c in name):
            raise BridgeError("cli_protocol", "目录清单含不受支持的字符。", 502)
        if type(file_type) is int and file_type in (0, 1):
            file_type = str(file_type)
        if file_type not in ("0", "1") or fid == "0":
            raise BridgeError("cli_protocol", "目录清单未提供可识别的文件类型。", 502)
        size = row.get("size")
        if type(size) is not int or not (0 <= size <= 2**63 - 1):
            size = None
        folder = file_type == "0"
        playable = not folder and Path(name).suffix.lower() in MEDIA_EXTS
        return cls(fid, name, folder, None if folder else size, playable)


def regular_inside(root, path, maximum=None):
    """Check raw path components before resolving. Refuse symlinks and junctions."""
    root = root.resolve(strict=True)
    try:
        relative = path.relative_to(root)
    except ValueError as error:
        raise BridgeError("cli_protocol", "CLI 生成的文件超出任务目录。", 502) from error
    if not relative.parts or ".." in relative.parts:
        raise BridgeError("cli_protocol", "CLI 生成的文件路径不安全。", 502)
    current = root
    try:
        for segment in relative.parts:
            current /= segment
            info = current.lstat()
            if stat.S_ISLNK(info.st_mode) or getattr(info, "st_file_attributes", 0) & 0x400:
                raise BridgeError("cli_protocol", "不读取链接或重解析点。", 502)
        if not stat.S_ISREG(info.st_mode) or (maximum is not None and info.st_size > maximum):
            raise BridgeError("cli_protocol", "CLI 返回的文件类型或大小不受支持。", 502)
        if current.resolve(strict=True) != current:
            raise BridgeError("cli_protocol", "CLI 文件路径发生变化。", 502)
    except OSError as error:
        raise BridgeError("cli_protocol", "找不到 CLI 声明已写出的文件。", 502) from error
    return current


class QuarkCli:
    def __init__(self, command, state_dir, distro=""):
        if not isinstance(command, list) or not 1 <= len(command) <= 8 or any(
            not isinstance(arg, str) or not arg or "\x00" in arg for arg in command
        ):
            raise BridgeError("config", "官方 CLI 命令配置无效。")
        if distro and (os.name != "nt" or not re.fullmatch(r"[\w .-]{1,100}", distro)):
            raise BridgeError("config", "WSL 发行版名称无效，或当前系统不是 Windows。")
        self.command = command
        self.state = state_dir.resolve(strict=True)
        self.distro = distro
        self.linux_state = None
        self.cache = OrderedDict()
        self.lock = threading.RLock()
        if distro:
            try:
                proc = subprocess.run(["wsl.exe", "-d", distro, "--exec", "wslpath", "-a", "-u",
                                       str(self.state)], timeout=20, stdout=subprocess.PIPE,
                                      stderr=subprocess.DEVNULL, check=True)
                mapped = proc.stdout.decode("utf-8").strip()
                if not mapped.startswith("/") or any(c in mapped for c in "\r\n\x00"):
                    raise ValueError("invalid mapping")
                self.linux_state = PurePosixPath(mapped)
            except (OSError, ValueError, subprocess.SubprocessError) as error:
                raise BridgeError("config", "无法访问所选 WSL 发行版或映射任务目录。", 503) from error

    def cli_path(self, path):
        if self.linux_state is None:
            return str(path)
        return str(self.linux_state.joinpath(*path.relative_to(self.state).parts))

    def artifact_path(self, work, value):
        if not isinstance(value, str) or not value or len(value) > 4096 or "\x00" in value:
            raise BridgeError("cli_protocol", "官方 browse 没有给出清单文件路径。", 502)
        if self.linux_state is None:
            raw = Path(value)
            path = raw if raw.is_absolute() else work / raw
        else:
            raw = PurePosixPath(value)
            base = PurePosixPath(self.cli_path(work))
            try:
                relative = raw.relative_to(base) if raw.is_absolute() else raw
            except ValueError as error:
                raise BridgeError("cli_protocol", "WSL 返回的清单路径超出任务目录。", 502) from error
            if any("\\" in part or ":" in part for part in relative.parts):
                raise BridgeError("cli_protocol", "WSL 返回的清单路径无效。", 502)
            path = work.joinpath(*relative.parts)
        return regular_inside(work, path, MAX_ARTIFACT)

    def args(self, work, request, timeout=None):
        if self.linux_state is None:
            return [*self.command, *request]
        prefix = ["wsl.exe", "-d", self.distro, "--cd", self.cli_path(work), "--exec"]
        # If Windows exits, Linux still has an independent time limit for each file operation.
        if timeout is not None:
            prefix += ["timeout", "--kill-after=6s", f"{timeout}s"]
        return [*prefix, *self.command, *request]

    def _run(self, work, action, parameters, timeout=65):
        try:
            out = subprocess.run(self.args(work, [action, *parameters], timeout),
                                 cwd=work, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                 stderr=subprocess.DEVNULL, timeout=timeout + 12,
                                 encoding="utf-8-sig", errors="replace")
        except subprocess.TimeoutExpired as error:
            raise BridgeError("cli_timeout", "官方 CLI 响应超时。", 504) from error
        except OSError as error:
            raise BridgeError("cli_missing", "启动官方 CLI 失败，请检查电脑端安装。", 503) from error
        if len(out.stdout) > 4 * 1024 * 1024:
            raise BridgeError("cli_protocol", "官方 CLI 输出超出预期。", 502)
        return result_for(out.stdout, out.returncode, action)

    def browse(self, parent, refresh=False):
        check_fid(parent)
        with self.lock:
            cached = self.cache.get(parent)
            if cached and not refresh and time.monotonic() - cached[0] < 90:
                self.cache.move_to_end(parent)
                return cached[1]
        # Use the documented task-directory result, not its limited stdout preview.
        with tempfile.TemporaryDirectory(prefix="browse-", dir=self.state) as name:
            work = Path(name).resolve(strict=True)
            data, artifact = self._run(work, "browse", [
                "--parent-fid", parent, "--all", "--page-size", "100", "--task-dir", self.cli_path(work)
            ])
            if data.get("hasMore") is True:
                raise BridgeError("cli_protocol", "官方 CLI 尚未完成此目录的分页。", 502)
            artifact_data = artifact.get("data") if artifact else None
            if not isinstance(artifact_data, dict):
                artifact_data = {}
            value = data.get("file_path") or artifact_data.get("file_path")
            path = self.artifact_path(work, value)
            entries = {}
            with path.open("r", encoding="utf-8-sig") as source:
                for number, line in enumerate(source, 1):
                    if number > MAX_ENTRIES:
                        raise BridgeError("list_limit", "目录项目过多，超出当前版本的浏览上限。", 422)
                    try:
                        entry = Entry.read(json.loads(line))
                    except (ValueError, UnicodeError) as error:
                        raise BridgeError("cli_protocol", "无法解析官方 CLI 的完整目录清单。", 502) from error
                    entries.setdefault(entry.fid, entry)
            rows = sorted(entries.values(), key=lambda e: (not e.folder, e.name.casefold(), e.fid))
        with self.lock:
            self.cache[parent] = (time.monotonic(), rows)
            self.cache.move_to_end(parent)
            while len(self.cache) > 12:
                self.cache.popitem(last=False)
        return rows

    def download(self, work, entry):
        check_fid(entry.fid)
        output = work / "data"
        output.mkdir()
        self._run(work, "download", ["--fid", entry.fid, "--output-dir", self.cli_path(output)], timeout=900)
        files = list(output.iterdir())
        if len(files) != 1:
            raise BridgeError("cli_protocol", "下载完成后未找到唯一的文件，未发布缓存。", 502)
        return regular_inside(output, files[0])

    def login(self, code=None):
        # Only the local PC owner calls this. The authorization code is never accepted over LAN.
        args = ["login"] if code is None else ["login", "--token", code]
        data, _ = self._run(self.state, "login", args, timeout=210)
        return data.get("status")
