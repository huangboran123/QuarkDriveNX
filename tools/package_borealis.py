"""Validate and package the unified Switch QuarkDriveNX NRO and SD card ZIP."""
from argparse import ArgumentParser
from hashlib import sha256
from pathlib import Path
from struct import unpack_from
from tarfile import open as open_tar
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile

from package import NAME, ROOT, verify

VERSION = "0.5.0"
REVISION = "5f08b286f3df737f3321d2247a6fe633fcead03c"
GLFW_HASH = "bbd2c42c660b725e9755eb417e40b373f0d4c03138c9b2e210d02cd308bd99cd"
PDF_HASH = "dc85000640a45d90ca9b77b061f6ca67cce0c4d4fbecf8819647baf573eef101"
ARCHIVE_HASH = "a3dc0872b1b39da34dc18ef1b944f0f11ffd37425d70ae04be679279f1cf43d2"


def source_zip(dist: Path, mupdf: Path, mupdf_license: bytes,
               libarchive: Path, archive_license: bytes,
               fonts_dir: Path | None = None) -> Path:
    path = dist / f"{NAME}-Source.zip"
    roots = ("native", "borealis", "include", "third_party", "licenses")
    allowed = {".cpp", ".hpp", ".c", ".h", ".txt", ".md", ".cmake", ".py", ".svg"}
    with ZipFile(path, "w", ZIP_DEFLATED, compresslevel=6) as source:
        for root in roots:
            for file in sorted((ROOT / root).rglob("*")):
                if file.is_file() and not file.is_symlink() and (file.suffix in allowed or file.name == "CMakeLists.txt"):
                    source.write(file, file.relative_to(ROOT).as_posix())
        for item in (
            "CMakeLists.txt", "source/util.cpp", "art/icon.jpg", "MEDIA-DEPENDENCIES.md",
            "tools/media-deps.json", "tools/build_pdf_lib.sh", "tools/mupdf_switch_compat.h",
            "tools/build_office_lib.sh", "tools/archive_readonly.cmake",
            "tools/package.py", "tools/package_borealis.py",
            "tools/import_wili_core.py", "tools/import_wili_osd.py",
        ):
            source.write(ROOT / item, item)
        source.writestr("licenses/MuPDF-COPYING.txt", mupdf_license)
        source.write(mupdf, "vendor/mupdf-1.28.6-source.tar.gz", compress_type=ZIP_STORED)
        source.writestr("licenses/Libarchive-COPYING.txt", archive_license)
        source.write(libarchive, "vendor/libarchive-3.8.11.tar.xz", compress_type=ZIP_STORED)
        if fonts_dir is not None and (fonts_dir / "NotoSansSC-OFL.txt").is_file():
            source.write(fonts_dir / "NotoSansSC-OFL.txt", "licenses/NotoSansSC-OFL.txt")
    return path


def main() -> None:
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("nro", type=Path, help="Built QuarkDriveNX.nro")
    parser.add_argument("borealis_source", type=Path, help="Pinned Borealis checkout")
    parser.add_argument("glfw_source_zip", type=Path, help="Verified GLFW 3.3.4 source ZIP")
    parser.add_argument("--mupdf-archive", type=Path, required=True, help="Verified MuPDF 1.28.6 tarball")
    parser.add_argument("--libarchive-archive", type=Path, required=True, help="Verified libarchive 3.8.11 tarball")
    parser.add_argument("--fonts-dir", type=Path, default=None, help="Optional fonts directory containing NotoSansSC-OFL.txt")
    options = parser.parse_args()

    if sha256(options.mupdf_archive.read_bytes()).hexdigest() != PDF_HASH:
        raise ValueError("Unexpected MuPDF source archive")
    with open_tar(options.mupdf_archive, "r:gz") as upstream:
        with upstream.extractfile("mupdf-1.28.6-source/COPYING") as license_file:
            mupdf_license = license_file.read()

    if sha256(options.libarchive_archive.read_bytes()).hexdigest() != ARCHIVE_HASH:
        raise ValueError("Unexpected libarchive source archive")
    with open_tar(options.libarchive_archive, "r:xz") as upstream:
        with upstream.extractfile("libarchive-3.8.11/COPYING") as license_file:
            archive_license = license_file.read()

    if sha256(options.glfw_source_zip.read_bytes()).hexdigest() != GLFW_HASH:
        raise ValueError("Unexpected GLFW source ZIP")
    with ZipFile(options.glfw_source_zip) as glfw:
        glfw_license = glfw.read("glfw-3.3.4/LICENSE.md")

    src = options.borealis_source
    if (src / ".git/HEAD").read_text(encoding="utf-8").strip() != REVISION:
        raise ValueError("Unexpected Borealis revision")

    data = options.nro.read_bytes()
    actual_version = verify(data)
    if actual_version != VERSION:
        raise ValueError(f"Expected NACP version {VERSION}, got {actual_version}")

    segments, = unpack_from("<I", data, 24)
    magic, _, _, _, _, _, romfs_offset, romfs_size = unpack_from("<4sI6Q", data, segments)
    if magic != b"ASET" or romfs_offset < 56 or romfs_size < 1024:
        raise ValueError("Expected embedded Borealis RomFS")
    if b".dksh" in data[segments + romfs_offset:segments + romfs_offset + romfs_size]:
        raise ValueError("Unexpected Deko3D shaders in the OpenGL release")

    dist = ROOT / "dist"
    dist.mkdir(parents=True, exist_ok=True)
    nro = dist / f"{NAME}.nro"
    archive = dist / f"{NAME}-Switch.zip"
    nro.write_bytes(data)

    directory = f"switch/{NAME}"
    entry = f"{directory}/{NAME}.nro"
    extern = src / "library" / "lib" / "extern"
    with ZipFile(archive, "w", ZIP_DEFLATED, compresslevel=9) as bundle:
        bundle.write(nro, entry)
        bundle.write(ROOT / "borealis/README.md", f"{directory}/README.md")
        bundle.write(ROOT / "borealis/WILIWILI-REFERENCE.md", f"{directory}/WILIWILI-REFERENCE.md")
        bundle.write(ROOT / "MEDIA-DEPENDENCIES.md", f"{directory}/MEDIA-DEPENDENCIES.md")
        bundle.write(ROOT / "tools/media-deps.json", f"{directory}/licenses/media-deps.json")
        for license_name in (
            "QuarkDrive-upstream-MIT.txt", "curl-COPYING.txt", "libnx-LICENSE.md",
            "nlohmann-json-LICENSE.txt", "qrcodegen-LICENSE.txt", "stb-LICENSE.txt",
            "zlib-LICENSE.txt", "mbedTLS-LICENSE.txt", "mpv-LICENSE.md", "FFmpeg-LICENSE.md",
            "wiliwili-COPYING.txt",
            "COPYING-GPLv2.txt", "COPYING-GPLv3.txt", "COPYING-LGPLv2.1.txt", "COPYING-LGPLv3.txt",
        ):
            bundle.write(ROOT / "licenses" / license_name, f"{directory}/licenses/{license_name}")
        for path, license_name in (
            (src / "LICENSE", "Borealis-LICENSE.txt"), (src / "NOTICE", "Borealis-NOTICE.txt"),
            (extern / "nanovg/LICENSE", "NanoVG-LICENSE.txt"), (extern / "yoga/LICENSE", "Yoga-LICENSE.txt"),
            (extern / "fmt/LICENSE", "fmt-LICENSE.txt"), (extern / "tweeny/LICENSE", "Tweeny-LICENSE.txt"),
            (extern / "switch-libpulsar/LICENSE.md", "Switch-libpulsar-LICENSE.md"),
            (src / "resources/material/LICENSE.txt", "MaterialIcons-LICENSE.txt"),
        ):
            bundle.write(path, f"{directory}/licenses/{license_name}")
        bundle.writestr(f"{directory}/licenses/GLFW-LICENSE.md", glfw_license)
        bundle.writestr(f"{directory}/licenses/MuPDF-COPYING.txt", mupdf_license)
        bundle.writestr(f"{directory}/licenses/Libarchive-COPYING.txt", archive_license)
        tinyxml = (extern / "tinyxml2/tinyxml2.cpp").read_text(encoding="utf-8")
        first_comment = tinyxml[:tinyxml.index("*/") + 2]
        bundle.writestr(f"{directory}/licenses/tinyxml2-LICENSE.txt", first_comment + "\n")
        if options.fonts_dir is not None and (options.fonts_dir / "NotoSansSC-OFL.txt").is_file():
            bundle.write(options.fonts_dir / "NotoSansSC-OFL.txt", f"{directory}/licenses/NotoSansSC-OFL.txt")

    with ZipFile(archive) as bundle:
        if bundle.testzip() is not None or bundle.read(entry) != data:
            raise ValueError("ZIP failed CRC or NRO verification")

    files = [
        nro,
        archive,
        source_zip(dist, options.mupdf_archive, mupdf_license, options.libarchive_archive, archive_license, options.fonts_dir),
    ]
    hashes = "".join(f"{sha256(file.read_bytes()).hexdigest()}  {file.name}\n" for file in files)
    (dist / "SHA256SUMS.txt").write_text(hashes, encoding="utf-8", newline="\n")
    print(f"{NAME} {VERSION}: RomFS {romfs_size} bytes, NACP and ZIP checked")
    print(hashes, end="")


if __name__ == "__main__":
    main()
