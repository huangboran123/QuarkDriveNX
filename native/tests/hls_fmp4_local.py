"""Decode local HLS fMP4 from the beginning and from a rebuilt seek window."""
from pathlib import Path
from subprocess import run
import sys


def main() -> None:
    ffmpeg, test, folder = map(Path, sys.argv[1:])
    folder.mkdir(parents=True, exist_ok=True)
    source = folder / "source"
    high = source / "high"
    export = folder / "export"
    high.mkdir(parents=True, exist_ok=True)
    flags = [str(ffmpeg), "-hide_banner", "-nostdin", "-v", "error", "-xerror"]
    run(
        [
            *flags, "-y",
            "-f", "lavfi", "-i", "testsrc2=size=160x96:rate=24",
            "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000",
            "-t", "4", "-c:v", "libx264", "-threads", "1", "-pix_fmt", "yuv420p",
            "-g", "24", "-sc_threshold", "0", "-bf", "0",
            "-c:a", "aac", "-f", "hls", "-hls_time", "1", "-hls_playlist_type", "vod",
            "-hls_flags", "independent_segments", "-hls_segment_type", "fmp4", "-hls_fmp4_init_filename", "init.mp4",
            "-hls_segment_filename", "part%d.m4s", "index.m3u8",
        ],
        cwd=high,
        check=True,
        timeout=15,
    )
    run([str(test), str(source), str(export)], check=True, timeout=6)
    # The application works around the old MOV demuxer's HLS seek reset by
    # opening a new VOD starting at the target segment, not by passing -ss.
    for manifest, low, high in [("index.m3u8", 90, 100), ("resume.m3u8", 44, 52)]:
        out = run(
            [
                *flags, "-progress", "pipe:1",
                "-protocol_whitelist", "file", "-allowed_extensions", "mp4",
                "-format_whitelist", "hls,mov", "-i", str(export / manifest),
                "-map", "0:v:0", "-map", "0:a:0", "-f", "null", "-",
            ],
            check=True,
            timeout=12,
            capture_output=True,
            text=True,
            encoding="utf-8",
        )
        frames = max((int(line.split("=")[1]) for line in out.stdout.splitlines() if line.startswith("frame=")), default=0)
        if not low <= frames <= high:
            raise AssertionError(f"Expected {low}–{high} decoded video frames, got {frames}: {out.stderr}")
        print(f"{manifest}: decoded {frames} frames and mapped the audio track")


if __name__ == "__main__":
    main()
