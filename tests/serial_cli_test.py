import importlib.util
import json
import os
import subprocess
import sys
import unittest
from pathlib import Path
from unittest.mock import Mock, call, patch

ROOT = Path(__file__).resolve().parents[1]
CLI = ROOT / "tools/sen6x_cli.py"
FIXTURE = ROOT / "build-tests/serial_protocol_test"


@unittest.skipUnless(importlib.util.find_spec("serial"), "requires pyserial")
class SerialStartupTest(unittest.TestCase):
    def setUp(self):
        spec = importlib.util.spec_from_file_location("sen6x_cli", CLI)
        self.cli = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.cli)

    def test_control_line_order(self):
        events = []

        class Port:
            def __setattr__(self, name, value):
                events.append((name, value))

            def open(self):
                events.append("open")

        with patch.object(self.cli.serial, "Serial", return_value=Port()):
            self.cli.open_without_reset("device", 1)

        self.assertEqual(
            events, [("port", "device"), "open", ("rts", False), ("dtr", False)]
        )

    def test_wait_for_particle_warmup(self):
        client = Mock()
        client.request.side_effect = [
            {
                "poll": poll,
                "result": 0,
                "sensor_status": "ready",
                "particle_status": status,
            }
            for poll, status in enumerate(
                ["unavailable", "unavailable", "partial", "complete"]
            )
        ]

        with patch.object(self.cli.time, "sleep"):
            reading = self.cli.wait_for_sample(client, 15)

        self.assertEqual(reading["poll"], 3)
        self.assertEqual(client.request.call_args_list, [call("read")] * 4)


@unittest.skipUnless(
    os.name == "posix" and importlib.util.find_spec("serial"),
    "requires POSIX and pyserial",
)
class SerialClientPseudoTerminalTest(unittest.TestCase):
    def setUp(self):
        import tty

        master, slave = os.openpty()
        self.addCleanup(os.close, master)
        self.addCleanup(os.close, slave)
        tty.setraw(slave)
        self.port = os.ttyname(slave)

        self.firmware = subprocess.Popen(
            [FIXTURE, "--stdio"], stdin=master, stdout=master
        )
        self.addCleanup(self.firmware.wait, 3)
        self.addCleanup(self.firmware.terminate)

    def cli(self, *args, code=0, stdin=None):
        run = subprocess.run(
            [sys.executable, CLI, "--port", self.port, "--json", *args],
            check=False,
            capture_output=True,
            text=True,
            timeout=5,
            input=stdin,
        )

        self.assertEqual(run.returncode, code, run.stderr)
        return run

    def test_read_and_watch(self):
        data = json.loads(self.cli("read").stdout)

        self.assertEqual(data["sensor_serial"], 'A"9\\Z')
        self.assertEqual(data["sensor_firmware"], "2.10")
        self.assertEqual(data["sample_age_ms"], 500)
        self.assertEqual(data["values"]["particles_03_05"], 0)
        self.assertIsNone(data["values"]["formaldehyde"])
        self.assertNotIn("pm25", data["values"])

        run = self.cli("watch", "mass", "--count", "2", "--interval", "0.01", "--logs")
        self.assertIn("test log", run.stderr)
        self.assertEqual(
            [
                json.loads(line)["mass_ug_m3"]["pm25"]
                for line in run.stdout.splitlines()
            ],
            [13.5, 13.5],
        )

    def test_settings_and_actions(self):
        self.cli("set", "report_interval", "120")
        self.cli("set", "auto_clean_interval", "7")
        self.cli("set", "report_interval", "1", code=1)
        self.cli("set", "auto_clean_interval", "7\npair", code=1)

        self.cli("set", "adaptive_reporting", "0")
        self.cli("set", "report_max_interval", "1800")
        self.cli("set", "report_learning_period", "45", code=1)

        self.assertEqual(
            json.loads(self.cli("settings").stdout),
            {
                "ok": True,
                "report_interval": 120,
                "auto_clean_interval": 7,
                "adaptive_reporting": False,
                "report_max_interval": 1800,
                "report_learning_period": 1440,
            },
        )

        self.assertTrue(json.loads(self.cli("clean").stdout)["queued"])
        self.assertIn("wrong_state", self.cli("pair", code=1).stderr)

    def test_reporting(self):
        data = json.loads(self.cli("watch", "reporting", "--count", "1").stdout)[
            "reporting"
        ]

        self.assertEqual(len(data), 11)
        self.assertEqual(
            data["temperature"],
            {"value": 20.1, "noise": 0.02, "threshold": 0.3, "last": 20, "age_s": 7},
        )
        self.assertIsNone(data["humidity"]["last"])
        self.assertNotIn("pm25", data)

    def test_shell_and_smoke_test(self):
        run = self.cli("shell", stdin="ping\nbad\ninfo\nexit\n")
        ping, info = map(json.loads, run.stdout.splitlines())
        self.assertTrue(ping["pong"])
        self.assertIn("firmware", info)
        self.assertIn("unknown_command", run.stderr)

        check = json.loads(self.cli("check").stdout)
        self.assertEqual(check["router"]["network_state"], "online")
        self.assertEqual(check["issues"], [])
        self.assertGreater(check["read"]["poll"], 7)

    def test_timeout(self):
        self.firmware.terminate()
        self.firmware.wait(timeout=2)
        self.assertIn("Timeout", self.cli("--timeout", "0.2", "ping", code=1).stderr)


if __name__ == "__main__":
    unittest.main()
