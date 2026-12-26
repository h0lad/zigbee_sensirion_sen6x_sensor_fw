import argparse
import hashlib
import json
import re
import struct
from pathlib import Path

OTA_HEADER = struct.Struct("<I5HIH32sI2H")
IMAGE_TAG = struct.Struct("<HI")


def identity():
    header = (Path(__file__).resolve().parents[1] / "main/ota_image.h").read_text()
    names = [
        "OTA_MANUFACTURER_CODE",
        "OTA_IMAGE_TYPE",
        "OTA_HARDWARE_VERSION",
        "OTA_SLOT_SIZE",
    ]

    return {
        name: int(re.search(rf"^#define {name} (\w+)$", header, re.MULTILINE)[1], 0)
        for name in names
    }


def encode_version(version):
    if not re.fullmatch(
        r"(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})", version
    ):
        raise ValueError("Version must be major.minor.patch")

    major, minor, patch = map(int, version.split("."))
    if max(major, minor, patch) > 255:
        raise ValueError("Version components must fit in one byte")

    return major << 24 | minor << 16 | patch << 8


def descriptor_text(application, start):
    value = application[start : start + 32]
    if b"\0" not in value:
        raise ValueError("Unterminated application descriptor")

    return value.split(b"\0", 1)[0].decode("ascii")


def validate_application(application, version, slot_size):
    if len(application) < 288 or len(application) > slot_size:
        raise ValueError("Application does not fit the OTA slot")
    if application[0] != 0xE9 or struct.unpack_from("<H", application, 12)[0] != 13:
        raise ValueError("Expected an ESP32-C6 application image")
    if struct.unpack_from("<I", application, 32)[0] != 0xABCD5432:
        raise ValueError("Application descriptor missing")

    if (
        descriptor_text(application, 48) != version
        or descriptor_text(application, 80) != "sen6x_zigbee"
    ):
        raise ValueError("Application identity/version differs from build metadata")

    if (
        application[23] != 1
        or hashlib.sha256(application[:-32]).digest() != application[-32:]
    ):
        raise ValueError("ESP application SHA-256 missing or incorrect")


def build_image(application, version, firmware_id):
    config = identity()
    validate_application(application, version, config["OTA_SLOT_SIZE"])

    file_version = encode_version(version)
    if (
        not re.fullmatch(rf"v?{re.escape(version)}-[0-9a-f]{{8}}", firmware_id)
        or firmware_id.encode() not in application
    ):
        raise ValueError("Firmware ID missing or inconsistent with application")

    header = OTA_HEADER.pack(
        0x0BEEF11E,
        0x0100,
        OTA_HEADER.size,
        4,
        config["OTA_MANUFACTURER_CODE"],
        config["OTA_IMAGE_TYPE"],
        file_version,
        2,
        f"SEN6x {firmware_id}".encode(),
        len(application) + OTA_HEADER.size + IMAGE_TAG.size,
        config["OTA_HARDWARE_VERSION"],
        config["OTA_HARDWARE_VERSION"],
    )

    return header + IMAGE_TAG.pack(0, len(application)) + application


def write_factory_images(factory, application, output_dir, stem):
    merged = factory.read_bytes()
    if merged[0x20000:] != application:
        raise ValueError("Factory image differs from OTA application")

    (output_dir / f"{stem}.factory.bin").write_bytes(merged)
    (output_dir / f"{stem}.app.bin").write_bytes(application)


def package(
    build_dir, output_dir, url=None, release_tag=None, commit=None, factory=None
):
    description = json.loads((build_dir / "project_description.json").read_text())
    version = description["project_version"]
    if (
        description["target"] != "esp32c6"
        or description["project_name"] != "sen6x_zigbee"
    ):
        raise ValueError("Expected a SEN6x ESP32-C6 build")

    firmware_id = (build_dir / "firmware_id.txt").read_text().strip()
    tag, _, revision = firmware_id.rpartition("-")

    if release_tag is not None and tag != release_tag:
        raise ValueError("Release tag differs from firmware")
    if commit is not None and revision != commit[:8]:
        raise ValueError("Commit differs from firmware")

    application = (build_dir / "sen6x_zigbee.bin").read_bytes()
    image = build_image(application, version, firmware_id)
    config = identity()
    stem = f"sen6x-zigbee-esp32c6-{firmware_id}"
    filename = f"{stem}.ota"
    if url and url.endswith("/"):
        url += filename

    entry = {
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
    }

    output_dir.mkdir(parents=True, exist_ok=True)
    if factory:
        write_factory_images(factory, application, output_dir, stem)

    (output_dir / filename).write_bytes(image)
    (output_dir / "index.json").write_text(json.dumps([entry], indent=2) + "\n")

    return entry


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", type=Path, default=Path("build"))
    parser.add_argument("--output-dir", type=Path, default=Path("build"))
    parser.add_argument("--url")
    parser.add_argument("--release-tag")
    parser.add_argument("--commit")
    parser.add_argument("--factory", type=Path)

    arguments = parser.parse_args()

    result = package(
        arguments.build_dir,
        arguments.output_dir,
        arguments.url,
        arguments.release_tag,
        arguments.commit,
        arguments.factory,
    )
    print(
        f"{result['fileName']}: {result['fileSize']} bytes, version 0x{result['fileVersion']:08x}"
    )


if __name__ == "__main__":
    main()
