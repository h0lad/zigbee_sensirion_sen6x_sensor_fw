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


def application(version="1.3.0"):
    data = bytearray(512)
    data[0] = 0xE9
    struct.pack_into("<H", data, 12, 13)

    struct.pack_into("<I", data, 32, 0xABCD5432)
    data[48 : 48 + len(version)] = version.encode()
    data[80:92] = b"sen6x_zigbee\0"
    return data


class BuildOtaTest(unittest.TestCase):
    def test_header_and_payload(self):
        data = application()
        image = ota.build_image(data, "1.3.0")

        fields = struct.unpack_from("<I5HIH32sI2H", image)

        self.assertEqual(
            fields[:8], (0x0BEEF11E, 0x0100, 60, 4, 0xFFF1, 0x0661, 0x01030000, 2)
        )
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
                ota.build_image(data, "1.3.0")
        with self.assertRaises(ValueError):
            ota.build_image(application(), "1.4.0")
        with self.assertRaises(ValueError):
            ota.build_image(application()[:100], "1.3.0")
        with self.assertRaises(ValueError):
            ota.build_image(application() + bytes(0x180000), "1.3.0")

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

            output = root / "artifact"
            url = "https://example.com/v1.3.0/firmware.ota"

            result = ota.package(build, output, url, "v1.3.0")

            image = (output / "sen6x-zigbee-esp32c6.ota").read_bytes()

            self.assertEqual(json.loads((output / "index.json").read_text()), [result])
            self.assertEqual(result["fileVersion"], 0x01030000)
            self.assertEqual(result["url"], url)
            self.assertEqual(result["sha512"], hashlib.sha512(image).hexdigest())
            self.assertEqual(result["fileSize"], len(image))
            with self.assertRaises(ValueError):
                ota.package(build, output, url, "v1.4.0")

            result = ota.package(build, output)
            self.assertEqual(result["url"], "sen6x-zigbee-esp32c6.ota")

            description["target"] = "esp32h2"
            (build / "project_description.json").write_text(json.dumps(description))
            with self.assertRaises(ValueError):
                ota.package(build, output)


if __name__ == "__main__":
    unittest.main()
