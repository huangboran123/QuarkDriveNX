"""Read only the private QuarkDriveNX test HID; never enumerate file storage or open a socket."""
import argparse
import json
import struct
import sys
import time


def decode(raw):
    raw=bytes(raw)  # hidapi on Windows supplies list[int], not a buffer object
    if len(raw) != 64 or bytes(raw[:6]) != b"\x01QDU1\x01":
        raise ValueError("不是云栈 USB 诊断报告")
    state, hw, codec, backend, flags, window = raw[6:12]
    seq, session, clock, position = struct.unpack_from("<4I", raw, 12)
    values = struct.unpack_from("<18H", raw, 28)
    def value(i, divisor=1):
        return None if values[i] == 65535 else values[i] / divisor if divisor != 1 else values[i]
    def label(index, names):
        return names[index] if index < len(names) else "未知"
    return dict(seq=seq, session=session, clock_ms=clock,
                state=label(state, ["待机", "打开中", "播放", "缓冲", "暂停", "跳转", "结束", "错误"]),
                decoder=label(hw, ["未确认", "软件", "NVTEGRA", "其他硬解"]),
                codec=label(codec, ["未知", "H.264", "HEVC", "VP9", "AV1", "MPEG2", "VP8", "MPEG4"]),
                backend=label(backend, ["未知", "OpenGL", "纯音频"]), hardware_requested=bool(flags & 1),
                tegra_seen=bool(flags & 4), reading=bool(flags & 2), window=bool(window),
                position_s=None if position == 0xffffffff else position / 1000,
                width=value(0), height=value(1), source_fps=value(2, 100), decode_fps=value(3, 100),
                present_fps=value(4, 100), gap_ms=value(5), render_ms=value(6), ui_ms=value(7),
                swap_ms=value(8), wake_ms=value(9), tegra_frames=value(10), decoder_drops=value(11),
                output_drops=value(12), copy_ms=value(13), MBps=value(14, 100), cache_s=value(15, 100),
                speed=value(16, 100), rebuffers=value(17))


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--seconds",type=int,default=45)
    ap.add_argument("--wait",type=int,default=0,help="最多等待专用 USB 接口出现的秒数；默认立即检查")
    args=ap.parse_args()
    if not 1<=args.seconds<=300: ap.error("单次采集限 1–300 秒")
    if not 0<=args.wait<=180: ap.error("等待连接限 0–180 秒")
    import hid
    deadline=time.monotonic()+args.wait
    while True:
        candidates=[d for d in hid.enumerate(0x1209,0x0001) if
                    d.get("usage_page")==0xff61 and d.get("usage")==0x31 and
                    d.get("product_string")=="QuarkDriveNX USB Live 2"]
        if candidates or time.monotonic()>=deadline: break
        time.sleep(min(1,max(0,deadline-time.monotonic())))
    if len(candidates)!=1:
        raise SystemExit("没有唯一的云栈诊断 HID。请先退出 MTP，在 hbmenu 打开「云栈 · USB 诊断 2」。")
    dev=hid.device()
    try:
        dev.open_path(candidates[0]["path"])
        start=time.monotonic()
        end=start+args.seconds
        last=None
        arrival=None
        while time.monotonic()<end:
            raw=dev.read(64,1100)
            if not raw: continue
            sample=decode(raw)
            if sample["seq"]!=last:
                now=time.monotonic()
                sample["host_elapsed_ms"]=round((now-start)*1000)
                sample["host_gap_ms"]=None if arrival is None else round((now-arrival)*1000)
                print(json.dumps(sample,ensure_ascii=False,separators=(",",":")),flush=True)
                last=sample["seq"]
                arrival=now
        if last is None: raise SystemExit("HID 已打开，但没有收到一条有效样本；未取得真机数据。")
    finally:
        dev.close()


if __name__=="__main__":
    try: main()
    except (ImportError,OSError,ValueError) as exc:
        print(str(exc),file=sys.stderr);sys.exit(1)
