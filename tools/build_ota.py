import argparse
import hashlib
import json
from pathlib import Path
import re
import struct


def identity():
    header = (Path(__file__).resolve().parents[1] / "main/ota_image.h").read_text()
    names = ["OTA_MANUFACTURER_CODE", "OTA_IMAGE_TYPE", "OTA_HARDWARE_VERSION", "OTA_SLOT_SIZE"]
    return {name: int(re.search(rf"^#define {name} (\w+)$", header, re.MULTILINE)[1], 0) for name in names}


def encode_version(version):
    if not re.fullmatch(r"(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})", version):
        raise ValueError("Version must be major.minor.patch")
    parts = [int(part) for part in version.split(".")]
    if max(parts) > 255:
        raise ValueError("Version components must fit in one byte")
    return parts[0] << 24 | parts[1] << 16 | parts[2] << 8


def descriptor_text(application, start):
    value = application[start:start + 32]
    if b"\0" not in value:
        raise ValueError("Unterminated application descriptor")
    return value.split(b"\0", 1)[0].decode("ascii")


def build_image(application, version):
    config = identity()
    if len(application) < 288 or len(application) > config["OTA_SLOT_SIZE"]:
        raise ValueError("Application does not fit the OTA slot")
    if application[0] != 0xE9 or struct.unpack_from("<H", application, 12)[0] != 13:
        raise ValueError("Expected an ESP32-C6 application image")
    if struct.unpack_from("<I", application, 32)[0] != 0xABCD5432:
        raise ValueError("Application descriptor missing")
    if descriptor_text(application, 48) != version or descriptor_text(application, 80) != "sen6x_zigbee":
        raise ValueError("Application identity/version differs from build metadata")
    file_version = encode_version(version)
    header = struct.pack(
        "<I5HIH32sI2H",
        0x0BEEF11E, 0x0100, 60, 4,
        config["OTA_MANUFACTURER_CODE"], config["OTA_IMAGE_TYPE"], file_version, 2,
        b"SEN6x-Router ESP32-C6", len(application) + 66,
        config["OTA_HARDWARE_VERSION"], config["OTA_HARDWARE_VERSION"],
    )
    return header + struct.pack("<HI", 0, len(application)) + application


def package(build_dir, output_dir, url=None, release_tag=None):
    description = json.loads((build_dir / "project_description.json").read_text())
    version = description["project_version"]
    if description["target"] != "esp32c6" or description["project_name"] != "sen6x_zigbee":
        raise ValueError("Expected a SEN6x ESP32-C6 build")
    if release_tag is not None and release_tag != f"v{version}":
        raise ValueError("Release tag must match the CMake project version")
    application = (build_dir / "sen6x_zigbee.bin").read_bytes()
    image = build_image(application, version)
    config = identity()
    filename = "sen6x-zigbee-esp32c6.ota"
    index = [{
        "manufacturerCode": config["OTA_MANUFACTURER_CODE"],
        "imageType": config["OTA_IMAGE_TYPE"],
        "fileVersion": encode_version(version),
        "fileSize": len(image),
        "fileName": filename,
        "modelId": "SEN6x-Router",
        "manufacturerName": ["DIY-SEN6"],
        "hardwareVersionMin": config["OTA_HARDWARE_VERSION"],
        "hardwareVersionMax": config["OTA_HARDWARE_VERSION"],
        "url": url or filename,
        "sha512": hashlib.sha512(image).hexdigest(),
    }]
    output_dir.mkdir(parents=True, exist_ok=True)
    (output_dir / filename).write_bytes(image)
    (output_dir / "index.json").write_text(json.dumps(index, indent=2) + "\n")
    return index[0]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", type=Path, default=Path("build"))
    parser.add_argument("--output-dir", type=Path, default=Path("build"))
    parser.add_argument("--url")
    parser.add_argument("--release-tag")
    arguments = parser.parse_args()
    result = package(arguments.build_dir, arguments.output_dir, arguments.url, arguments.release_tag)
    print(f"{result['fileName']}: {result['fileSize']} bytes, version 0x{result['fileVersion']:08x}")


if __name__ == "__main__":
    main()
