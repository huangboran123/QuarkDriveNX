"""Validate the NRO header and assets, then stage the SD card ZIP."""
from hashlib import sha256
from pathlib import Path
from struct import unpack_from
from zipfile import ZIP_DEFLATED, ZipFile

ROOT = Path(__file__).resolve().parent.parent
NAME = "QuarkDriveNX"


def verify(data: bytes) -> str:
    if len(data) < 128 or data[16:20] != b"NRO0":
        raise ValueError("Missing NRO0 header")
    nro_length, = unpack_from("<I", data, 24)
    if not 128 <= nro_length <= len(data) - 56:
        raise ValueError("Invalid NRO segment size")
    magic, version, icon_at, icon_size, nacp_at, nacp_size, rom_at, rom_size = unpack_from(
        "<4sI6Q", data, nro_length
    )
    if magic != b"ASET" or version != 0:
        raise ValueError("Missing asset table")
    for offset, length in ((icon_at, icon_size), (nacp_at, nacp_size), (rom_at, rom_size)):
        if length and (offset < 56 or nro_length + offset + length > len(data)):
            raise ValueError("Invalid asset offset")
    icon = data[nro_length + icon_at:nro_length + icon_at + icon_size]
    if len(icon) < 128 or len(icon) > 131072 or not icon.startswith(b"\xff\xd8"):
        raise ValueError("Missing Homebrew Menu JPEG icon")
    if nacp_size != 0x4000:
        raise ValueError("Missing NACP")
    nacp = data[nro_length + nacp_at:nro_length + nacp_at + nacp_size]
    title = nacp[:0x200].split(b"\0", 1)[0].decode("utf-8")
    version = nacp[0x3060:0x3070].split(b"\0", 1)[0].decode("ascii")
    if not title.startswith("云栈") or not version:
        raise ValueError("Invalid title or version in NACP")
    return version


def main() -> None:
    data = (ROOT / f"{NAME}.nro").read_bytes()
    version = verify(data)
    dist = ROOT / "dist"
    dist.mkdir(exist_ok=True)
    nro = dist / f"{NAME}.nro"
    nro.write_bytes(data)
    archive = dist / f"{NAME}-Switch.zip"
    directory = f"switch/{NAME}"
    entry = f"{directory}/{NAME}.nro"
    with ZipFile(archive, "w", ZIP_DEFLATED, compresslevel=9) as bundle:
        bundle.write(nro, entry)
        bundle.write(ROOT / "README.md", f"{directory}/README-上机测试.md")
        bundle.write(ROOT / "HOME-MENU.md", f"{directory}/HOME-MENU.md")
        bundle.write(ROOT / "PLAYBACK-COMPARISON.md", f"{directory}/PLAYBACK-COMPARISON.md")
        bundle.write(ROOT / "MEDIA-DEPENDENCIES.md", f"{directory}/MEDIA-DEPENDENCIES.md")
        bundle.write(ROOT / "tools" / "media-deps.json", f"{directory}/licenses/media-deps.json")
        for license_name in (
            "QuarkDrive-upstream-MIT.txt", "curl-COPYING.txt", "libnx-LICENSE.md",
            "nlohmann-json-LICENSE.txt", "qrcodegen-LICENSE.txt", "stb-LICENSE.txt",
            "zlib-LICENSE.txt", "mbedTLS-LICENSE.txt", "mpv-LICENSE.md", "FFmpeg-LICENSE.md",
            "COPYING-GPLv2.txt", "COPYING-GPLv3.txt", "COPYING-LGPLv2.1.txt", "COPYING-LGPLv3.txt",
        ):
            bundle.write(ROOT / "licenses" / license_name, f"{directory}/licenses/{license_name}")
    with ZipFile(archive) as bundle:
        if bundle.testzip() is not None or bundle.read(entry) != data:
            raise ValueError("Packaged NRO did not pass verification")
    checksums = "".join(
        f"{sha256(path.read_bytes()).hexdigest()}  {path.name}\n" for path in (nro, archive)
    )
    (dist / "SHA256SUMS.txt").write_text(checksums, encoding="utf-8", newline="\n")
    print(f"QuarkDriveNX {version}: NRO assets and ZIP checked")
    print(checksums, end="")


if __name__ == "__main__":
    main()
