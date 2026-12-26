import hashlib
import importlib.util
import json
import struct
import tempfile
import unittest
from pathlib import Path

spec = importlib.util.spec_from_file_location(
    "build_ota", Path(__file__).resolve().parents[1] / "tools/build_ota.py"
)
ota = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ota)


BUILD_ID = "v1.3.0-abcdef12"
STEM = f"sen6x-zigbee-esp32c6-{BUILD_ID}"


def application(version="1.3.0"):
    data = bytearray(512)
    data[0] = 0xE9
    struct.pack_into("<H", data, 12, 13)

    struct.pack_into("<I", data, 32, 0xABCD5432)
    data[48 : 48 + len(version)] = version.encode()
    data[80:93] = b"sen6x_zigbee\0"
    data[320 : 320 + len(BUILD_ID)] = BUILD_ID.encode()

    data[23] = 1
    data[-32:] = hashlib.sha256(data[:-32]).digest()
    return data


class BuildOtaTest(unittest.TestCase):
    def test_header_and_payload(self):
        data = application()
        image = ota.build_image(data, "1.3.0", BUILD_ID)

        fields = struct.unpack_from("<I5HIH32sI2H", image)

        self.assertEqual(
            fields[:8], (0x0BEEF11E, 0x0100, 60, 4, 0xFFF1, 0x0661, 0x01030000, 2)
        )
        self.assertEqual(fields[8].rstrip(b"\0"), f"SEN6x {BUILD_ID}".encode())
        self.assertEqual(fields[9:], (len(image), 1, 1))
        self.assertEqual(struct.unpack_from("<HI", image, 60), (0, len(data)))
        self.assertEqual(image[66:], data)

    def test_version_encoding(self):
        self.assertEqual(ota.encode_version("255.255.255"), 0xFFFFFF00)
        self.assertLess(ota.encode_version("1.3.255"), ota.encode_version("1.4.0"))

        for value in ["1.3", "1.3.0-rc1", "1.3.0.0", "01.3.0", "1.256.0", "-1.0.0"]:
            with self.subTest(value=value), self.assertRaises(ValueError):
                ota.encode_version(value)

    def test_reject_incompatible_application(self):
        for offset in [0, 12, 32, 48, 80]:
            data = application()
            data[offset] ^= 1
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                ota.build_image(data, "1.3.0", BUILD_ID)
        with self.assertRaises(ValueError):
            ota.build_image(application(), "1.4.0", BUILD_ID)
        with self.assertRaises(ValueError):
            ota.build_image(application()[:100], "1.3.0", BUILD_ID)
        with self.assertRaises(ValueError):
            ota.build_image(application() + bytes(0x180000), "1.3.0", BUILD_ID)

    def test_reject_damaged_application(self):
        data = application()
        data[310] ^= 1

        for damaged in [data, application()[:-8], application() + bytes(8)]:
            with self.assertRaisesRegex(ValueError, "SHA-256"):
                ota.build_image(damaged, "1.3.0", BUILD_ID)

    def test_index_and_release_tag(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            build = root / "build"
            build.mkdir()
            (build / "sen6x_zigbee.bin").write_bytes(application())
            description = {
                "target": "esp32c6",
                "project_name": "sen6x_zigbee",
                "project_version": "1.3.0",
            }
            (build / "project_description.json").write_text(json.dumps(description))
            (build / "firmware_id.txt").write_text(BUILD_ID)

            output = root / "artifact"
            url = "https://example.com/v1.3.0/"

            factory = build / "factory.bin"
            factory.write_bytes(bytes(0x20000) + application())

            result = ota.package(build, output, url, "v1.3.0", "abcdef1234", factory)

            image = (output / f"{STEM}.ota").read_bytes()
            self.assertEqual((output / f"{STEM}.app.bin").read_bytes(), application())
            self.assertEqual(
                (output / f"{STEM}.factory.bin").read_bytes(), factory.read_bytes()
            )

            with self.assertRaisesRegex(ValueError, "Commit"):
                ota.package(build, output, commit="12345678")

            factory.write_bytes(bytes(0x20000) + application("1.2.3"))
            with self.assertRaisesRegex(ValueError, "Factory"):
                ota.package(build, output, factory=factory)

            self.assertEqual(json.loads((output / "index.json").read_text()), [result])
            self.assertEqual(result["fileVersion"], 0x01030000)
            self.assertEqual(result["url"], url + f"{STEM}.ota")
            self.assertEqual(result["sha512"], hashlib.sha512(image).hexdigest())
            self.assertEqual(result["fileSize"], len(image))
            with self.assertRaises(ValueError):
                ota.package(build, output, url, "v1.4.0")

            result = ota.package(build, output)
            self.assertEqual(result["url"], f"{STEM}.ota")

            description["target"] = "esp32h2"
            (build / "project_description.json").write_text(json.dumps(description))
            with self.assertRaises(ValueError):
                ota.package(build, output)


if __name__ == "__main__":
    unittest.main()
