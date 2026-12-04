"""Cloud Vault NX PC bridge. No listener is created unless the owner explicitly invokes serve."""

import argparse
import base64
import getpass
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading
from urllib import request, error

from quark_cli import BridgeError, QuarkCli
from service import FileSlice, Service, auth_url, json_reply, local_ipv4

DEFAULT_STATE = Path.home() / ".quarkdrive-nx"
BRIDGE_PORT = 8877
MAX_BODY = 3072


def read_config(root):
    try:
        with (root / "bridge.json").open(encoding="utf-8") as source:
            data = json.load(source)
        if not isinstance(data, dict) or data.get("protocol") != 1 or not local_ipv4(data.get("bind")):
            raise ValueError("invalid configuration")
        if not re.fullmatch(r"[0-9a-f]{64}", data["key"]) or type(data["port"]) is not int or \
                not 1024 <= data["port"] <= 65535:
            raise ValueError("invalid port or pairing")
        media = data.get("media_port")
        if media is not None and (type(media) is not int or not 1024 <= media <= 65535 or media == data["port"]):
            raise ValueError("invalid media port")
        if not isinstance(data["distro"], str):
            raise ValueError("invalid distro")
        return data
    except (OSError, TypeError, ValueError, KeyError) as exc:
        raise BridgeError("config", "桥接配置不存在或无效，请先在电脑运行 init。") from exc


def openssl_path(explicit):
    if explicit:
        candidate = Path(explicit)
        if candidate.is_file():
            return str(candidate.resolve())
        raise BridgeError("config", "指定的 OpenSSL 程序不存在。")
    exe = shutil.which("openssl")
    if exe:
        return exe
    git = shutil.which("git")
    if os.name == "nt" and git:
        git_root = Path(git).resolve().parent.parent
        candidate = git_root / "usr" / "bin" / "openssl.exe"
        if candidate.is_file():
            return str(candidate)
    raise BridgeError("config", "需要 OpenSSL 生成配对证书；Windows 可用 Git for Windows 自带版本。")


def init_config(root, args):
    if not local_ipv4(args.bind):
        raise BridgeError("config", "请使用电脑的内网 IPv4 地址，如 192.168.x.x；不支持通配或公网。")
    if not 1024 <= args.port <= 65535 or (args.media_port is not None and (
            not 1024 <= args.media_port <= 65535 or args.media_port == args.port)):
        raise BridgeError("config", "控制端口和播放端口须为 1024～65535 的不同端口。")
    if args.distro and os.name != "nt":
        raise BridgeError("config", "只有 Windows 电脑桥接端使用 --distro。")
    if os.name == "nt" and not args.distro and not args.cli:
        raise BridgeError("config", "官方 CLI 在 Windows 应放在 WSL 中运行，请指定 --distro。")
    if args.cli and args.script:
        raise BridgeError("config", "--cli 和 --script 不能同时使用。")
    command = args.cli or (["node", args.script] if args.script else ["quarkclouddrive"])
    exe = openssl_path(args.openssl)
    root.mkdir(parents=True, exist_ok=True, mode=0o700)
    root = root.resolve(strict=True)
    names = ("bridge.json", "client.ini", "bridge-ca.pem", "server.crt", "server.key")
    if any((root / n).exists() for n in names):
        raise BridgeError("config", "配对文件已存在，不覆盖。需要重新配对时使用新的 --state 目录。")

    with tempfile.TemporaryDirectory(prefix="cert-", dir=root) as temp:
        work = Path(temp)
        def run(*parts, data=None):
            try:
                return subprocess.run([exe, *parts], input=data, timeout=40, check=True, stdout=subprocess.PIPE,
                                      stderr=subprocess.DEVNULL, cwd=work).stdout
            except (OSError, subprocess.SubprocessError) as exc:
                raise BridgeError("config", "生成 TLS 证书失败，请检查 OpenSSL 版本。") from exc
        ca_cfg = ("[req]\nprompt=no\ndistinguished_name=dn\nx509_extensions=ca\n"
                  "[dn]\nCN=Cloud Vault NX Pairing CA\n[ca]\nbasicConstraints=critical,CA:TRUE,pathlen:0\n"
                  "keyUsage=critical,keyCertSign,cRLSign\nsubjectKeyIdentifier=hash\n")
        cert_cfg = ("basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature,keyEncipherment\n"
                    f"extendedKeyUsage=serverAuth\nsubjectAltName=IP:{args.bind}\n")
        (work / "ca.cfg").write_text(ca_cfg, encoding="utf-8")
        (work / "server.ext").write_text(cert_cfg, encoding="utf-8")
        run("req", "-new", "-newkey", "rsa:2048", "-nodes", "-x509", "-days", "730",
            "-config", "ca.cfg", "-keyout", "temp-ca.key", "-out", "bridge-ca.pem")
        run("req", "-new", "-newkey", "rsa:2048", "-nodes", "-subj", f"/CN={args.bind}",
            "-keyout", "server.key", "-out", "server.csr")
        run("x509", "-req", "-days", "365", "-in", "server.csr", "-CA", "bridge-ca.pem",
            "-CAkey", "temp-ca.key", "-CAcreateserial", "-extfile", "server.ext", "-out", "server.crt")
        run("verify", "-CAfile", "bridge-ca.pem", "-verify_ip", args.bind, "server.crt")
        public = run("x509", "-in", "server.crt", "-pubkey", "-noout")
        der = run("pkey", "-pubin", "-outform", "DER", data=public)
        pin = base64.b64encode(hashlib.sha256(der).digest()).decode("ascii")
        key = secrets.token_hex(32)
        settings = dict(protocol=1, bind=args.bind, port=args.port, media_port=args.media_port,
                        key=key, cli=command, distro=args.distro)
        (work / "bridge.json").write_text(json.dumps(settings, ensure_ascii=False, indent=2) + "\n",
                                          encoding="utf-8")
        (work / "client.ini").write_text(
            f"url=https://{args.bind}:{args.port}\nkey={key}\npin=sha256//{pin}\n",
            encoding="utf-8")
        for name in ("client.ini", "bridge.json", "server.key"):
            (work / name).chmod(0o600)
        for name in names:
            with (root / name).open("xb") as dest, (work / name).open("rb") as source:
                shutil.copyfileobj(source, dest)
            if name in ("client.ini", "bridge.json", "server.key"):
                (root / name).chmod(0o600)
    print("已生成配对文件，没有启动服务。只复制 client.ini 和 bridge-ca.pem 到 SD；不要发送给别人。")


class BridgeServer(ThreadingHTTPServer):
    daemon_threads = True
    request_queue_size = 16

    def __init__(self, endpoint, application, context):
        self.app = application
        self.context = context
        self.workers = threading.BoundedSemaphore(12)
        super().__init__(endpoint, Handler)

    def process_request(self, sock, address):
        if not self.workers.acquire(blocking=False):
            self.close_request(sock)
            return
        try:
            super().process_request(sock, address)
        except BaseException:
            self.workers.release()
            raise

    def process_request_thread(self, sock, address):
        stream = sock
        try:
            sock.settimeout(12)
            if self.context is not None:
                stream = self.context.wrap_socket(sock, server_side=True)
            self.finish_request(stream, address)
        except (OSError, ValueError):
            pass
        finally:
            self.shutdown_request(stream)
            self.workers.release()

    def handle_error(self, sock, address):
        # No tracebacks containing request data or private URLs.
        return


class Handler(BaseHTTPRequestHandler):
    server_version = "CloudVaultNX/1"
    sys_version = ""

    def log_message(self, fmt, *args):
        # Do not log Authorization, query strings, tickets, or browsing paths.
        return

    def _dispatch(self):
        self.close_connection = True
        data = None
        if self.command == "POST":
            lengths = self.headers.get_all("Content-Length") or []
            if len(lengths) != 1 or not re.fullmatch(r"[0-9]{1,4}", lengths[0]) or \
                    int(lengths[0]) > MAX_BODY or self.headers.get("Transfer-Encoding"):
                reply = json_reply(400, {"error": "bad_request", "message": "请求数据无效。"})
            else:
                try:
                    data = json.loads(self.rfile.read(int(lengths[0])).decode("utf-8"))
                    reply = None
                except (ValueError, UnicodeError, RecursionError, OSError):
                    reply = json_reply(400, {"error": "bad_request", "message": "请求数据无效。"})
        else:
            reply = None
        if reply is None:
            # This adapter passes only the two request headers that the application understands.
            headers = {k: self.headers[k] for k in ("Authorization", "Range") if self.headers.get(k) is not None}
            reply = self.server.app.serve(self.command, self.path, headers, data,
                                          self.client_address[0], media=self.server.context is None)
        content = reply.body
        try:
            self.send_response(reply.status)
            for key, value in reply.headers.items():
                self.send_header(key, value)
            self.send_header("Connection", "close")
            self.end_headers()
            if self.command == "HEAD":
                return
            if isinstance(content, FileSlice):
                remaining = content.length
                with content.source.open("rb") as inp:
                    inp.seek(content.offset)
                    while remaining:
                        chunk = inp.read(min(remaining, 256 * 1024))
                        if not chunk:
                            break
                        self.wfile.write(chunk)
                        remaining -= len(chunk)
            else:
                self.wfile.write(content)
        except (OSError, ValueError):
            pass
        finally:
            if isinstance(content, FileSlice):
                content.release()

    do_GET = _dispatch
    do_HEAD = _dispatch
    do_POST = _dispatch
    do_DELETE = _dispatch


def serve(root, config):
    runner = QuarkCli(config["cli"], root, config["distro"])
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(root / "server.crt", root / "server.key")
    app = Service(runner, root, config["bind"], config["key"], config["media_port"])
    media_server = None
    media_thread = None
    try:
        with BridgeServer((config["bind"], config["port"]), app, context) as server:
            if config["media_port"]:
                media_server = BridgeServer((config["bind"], config["media_port"]), app, None)
                media_thread = threading.Thread(target=media_server.serve_forever, daemon=True)
                media_thread.start()
            print(f"云栈桥接已手动启动：{config['bind']}:{config['port']}（HTTPS），按 Ctrl+C 关闭。", flush=True)
            if media_thread:
                print("已开启实验性局域网播放端口；应仅在可信局域网使用。", flush=True)
            server.serve_forever()
    except KeyboardInterrupt:
        print("\n正在关闭桥接。正在进行的官方 CLI 操作可能需要收尾。")
    finally:
        if media_thread:
            media_server.shutdown()
            media_thread.join()
        if media_server:
            media_server.server_close()
        app.close()


def local_qr(root, config, value=None, clear=False):
    context = ssl.create_default_context(cafile=str(root / "bridge-ca.pem"))
    body = None if clear else json.dumps({"url": auth_url(value)}).encode("utf-8")
    req = request.Request(f"https://{config['bind']}:{config['port']}/v1/qr", data=body,
                          method="DELETE" if clear else "POST",
                          headers={"Authorization": "Bearer " + config["key"], "Content-Type": "application/json"})
    # No proxy: the QR control message always goes directly to the local computer.
    opener = request.build_opener(request.ProxyHandler({}), request.HTTPSHandler(context=context))
    try:
        with opener.open(req, timeout=5) as response:
            if response.status != 200:
                raise OSError()
    except (OSError, error.URLError) as exc:
        raise BridgeError("offline", "电脑桥接未启动或无法通过本机证书验证。") from exc


def secret_input(prompt):
    if not sys.stdin.isatty():
        raise BridgeError("input", "请在电脑的交互终端输入，不接受重定向或命令行参数。")
    return getpass.getpass(prompt).strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--state", type=Path, default=DEFAULT_STATE, help="电脑本地配置与缓存目录")
    sub = parser.add_subparsers(dest="command", required=True)
    init = sub.add_parser("init", help="生成配对配置和证书，不启动服务")
    init.add_argument("--bind", required=True, help="电脑的固定内网 IPv4")
    init.add_argument("--port", type=int, default=BRIDGE_PORT)
    init.add_argument("--media-port", type=int, help="另开只读 HTTP 播放端口；默认关闭")
    init.add_argument("--distro", default="", help="Windows 的 WSL 发行版名称")
    init.add_argument("--script", help="官方 quark-drive.cjs 的绝对路径，WSL 下应使用 Linux 路径")
    init.add_argument("--cli", nargs="+", help="官方程序的启动参数（不使用 shell）")
    init.add_argument("--openssl", help="仅用于 init 的 OpenSSL 程序路径")
    sub.add_parser("serve", help="明确启动桥接端")
    sub.add_parser("login", help="在此电脑用官方 CLI 打开浏览器授权")
    sub.add_parser("share-qr", help="将官方授权 URL 短暂共享到已配对 Switch 的屏幕")
    sub.add_parser("finish-login", help="仅在电脑安全提示下输入官方一次性授权码")
    sub.add_parser("clear-qr", help="立刻清除已共享的授权二维码")
    args = parser.parse_args()
    root = args.state.expanduser().resolve()
    try:
        if args.command == "init":
            init_config(root, args)
            return 0
        config = read_config(root)
        if args.command == "serve":
            serve(root, config)
        elif args.command == "share-qr":
            local_qr(root, config, secret_input("官方 CLI 本次输出的 HTTPS 授权链接（不回显）："))
            print("已就绪。Switch 按 ZL 获取二维码，3 分钟内有效。")
        elif args.command == "clear-qr":
            local_qr(root, config, clear=True)
            print("二维码已清除。")
        else:
            code = None
            if args.command == "finish-login":
                code = secret_input("官方一次性授权码（只在本机输入，不回显）：")
                if not re.fullmatch(r"[A-Za-z0-9._~-]{8,512}", code):
                    raise BridgeError("input", "授权码格式无效，请只输入官方回跳 URL 中的 code 值。")
            QuarkCli(config["cli"], root, config["distro"]).login(code)
            if code:
                try:
                    local_qr(root, config, clear=True)
                except BridgeError:
                    pass
            print("官方 CLI 已确认授权。Switch 按 X 刷新。")
    except BridgeError as exc:
        print(str(exc), file=sys.stderr)
        return 1
    except (OSError, ValueError):
        print("本地文件、证书或端口无法使用；请检查配置，程序不会打印凭据。", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
