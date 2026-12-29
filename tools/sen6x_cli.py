import argparse
import errno
import json
import math
import secrets
import sys
import time

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    sys.exit("Install pyserial with python3 -m pip install pyserial==3.5")


class CommandError(Exception):
    pass


def select_port(port):
    if port:
        return port

    devices = [
        p.device for p in list_ports.comports() if (p.vid, p.pid) == (0x303A, 0x1001)
    ]
    if len(devices) != 1:
        raise CommandError(
            "Expected one ESP USB Serial/JTAG device. Run 'ports' and specify --port."
        )
    return devices[0]


def open_without_reset(port, timeout):
    link = serial.Serial(baudrate=115200, timeout=0.1, write_timeout=timeout)
    link.port = select_port(port)
    link.open()

    try:
        link.rts = False
        link.dtr = False
    except OSError as exc:
        if exc.errno != errno.ENOTTY:
            link.close()
            raise

    return link


def decode_reply(payload):
    try:
        reply = json.loads(payload)
    except (ValueError, UnicodeError) as exc:
        raise CommandError("Malformed response from firmware") from exc

    if not isinstance(reply, dict) or not isinstance(reply.get("ok"), bool):
        raise CommandError("Unexpected response from firmware")
    if not reply["ok"]:
        raise CommandError(reply.get("error", "Command rejected"))
    return reply


class Client:
    def __init__(self, link, timeout=3.0, logs=False):
        self.link = link
        self.timeout = timeout
        self.logs = logs

    def request(self, command):
        if (
            not command
            or not command.isascii()
            or not command.isprintable()
            or len(command) > 85
        ):
            raise CommandError(
                "Expected one command of 1–85 printable ASCII characters"
            )

        tag = secrets.token_hex(4)
        message = f"@{tag} {command}\n".encode()
        if self.link.write(message) != len(message):
            raise CommandError("Incomplete serial write")

        return self._wait_for_reply(tag, command)

    def _wait_for_reply(self, tag, command):
        prefix = f"SEN6X {tag} ".encode()
        deadline = time.monotonic() + self.timeout
        pending = bytearray()

        while time.monotonic() < deadline:
            pending.extend(self.link.read(min(self.link.in_waiting, 2048) or 1))
            while b"\n" in pending:
                line, _, pending = pending.partition(b"\n")
                if not line.startswith(prefix):
                    if self.logs and line.strip():
                        print(line.decode(errors="replace").rstrip(), file=sys.stderr)
                    continue

                return decode_reply(line[len(prefix) :])

            if len(pending) > 4096:
                pending.clear()

        raise CommandError(
            f"Timeout waiting for {command!r}. No retry was sent. "
            "Check device state before repeating an action."
        )


def wait_for_sample(client, wait):
    deadline = time.monotonic() + wait
    first_poll = None

    while True:
        try:
            reading = client.request("read")
        except CommandError as exc:
            if str(exc) != "no_poll_yet" or time.monotonic() >= deadline:
                raise
        else:
            if first_poll is None:
                first_poll = reading["poll"]
            fresh = (
                reading["poll"] != first_poll
                and reading["sensor_status"] == "ready"
                and reading["result"] == 0
            )
            warming_up = reading["particle_status"] in ("unavailable", "partial")
            expired = time.monotonic() >= deadline
            if fresh and (not warming_up or expired):
                return reading

            if expired:
                raise CommandError(
                    f"No fresh sample: {reading['sensor_status']} (result {reading['result']})"
                )
        time.sleep(0.5)


def sample_issues(reading):
    issues = []
    if reading["sample_age_ms"] is None or reading["sample_age_ms"] > 10000:
        issues.append("stale sample")
    if reading["particle_status"] != "complete":
        issues.append("particle status: " + reading["particle_status"])

    flags = reading["device_status"]
    if flags is None:
        issues.append("device status unavailable")
    elif flags:
        names = {
            21: "fan speed warning",
            12: "CO2-1",
            11: "PM",
            10: "formaldehyde",
            9: "CO2-2",
            7: "gas",
            6: "temperature/humidity",
            4: "fan",
        }
        issues.append(
            f"device status 0x{flags:08x} "
            + ", ".join(name for bit, name in names.items() if flags & (1 << bit))
        )

    for field in ("humidity", "temperature"):
        if reading["values"][field] is None:
            issues.append("missing " + field)

    return issues


def run_read_only_check(client, wait):
    ping = client.request("ping")
    if ping.get("protocol") != 1 or ping.get("pong") is not True:
        raise CommandError("Unexpected firmware protocol")

    info = client.request("info")
    reading = wait_for_sample(client, wait)
    router = client.request("router")
    settings = client.request("settings")
    issues = sample_issues(reading)

    return {
        "ok": not issues,
        "issues": issues,
        "info": info,
        "read": reading,
        "router": router,
        "settings": settings,
    }


def output(data, compact):
    print(json.dumps(data, indent=None if compact else 2, allow_nan=False), flush=True)


def shell(client, compact):
    print("SEN6x USB console. Type help for commands, exit to quit.", file=sys.stderr)

    while True:
        print("sen6x> ", file=sys.stderr, end="", flush=True)
        try:
            command = input().strip()
        except EOFError:
            return

        if command in ("exit", "quit"):
            return
        if command:
            try:
                output(client.request(command), compact)
            except CommandError as exc:
                print(exc, file=sys.stderr)


def positive(value):
    number = float(value)
    if not math.isfinite(number) or number <= 0:
        raise argparse.ArgumentTypeError("expected a positive, finite number")
    return number


def watch(client, command, limit, interval):
    count = 0

    while not limit or count < limit:
        try:
            output(client.request(command), True)
        except CommandError as exc:
            if str(exc) != "no_poll_yet":
                raise
            output({"ok": False, "error": str(exc)}, True)

        count += 1
        if count != limit:
            time.sleep(interval)


def parse_arguments():
    parser = argparse.ArgumentParser(
        description="USB test client for the SEN6x Zigbee router. Requires pyserial 3.5.",
        epilog=(
            "Commands: ports, shell (default), check, watch [read|mass|router|reporting], help, ping, info, read, mass, "
            "router, reporting, settings, set adaptive_reporting 0|1, set report_interval SECONDS, "
            "set report_max_interval SECONDS, set report_learning_period MINUTES, "
            "set auto_clean_interval DAYS, clean, publish, pair"
        ),
    )
    parser.add_argument(
        "-p",
        "--port",
        help="e.g. /dev/ttyACM0 or COM4. Auto-selects a single ESP USB device.",
    )
    parser.add_argument(
        "--timeout", type=positive, default=3, help="response timeout in seconds"
    )
    parser.add_argument(
        "--wait",
        type=positive,
        default=15,
        help="seconds for check to wait for a sensor",
    )
    parser.add_argument(
        "--interval", type=positive, default=2, help="seconds between watch requests"
    )
    parser.add_argument(
        "--count",
        type=int,
        default=0,
        help="stop watch after N responses (0 for unlimited)",
    )
    parser.add_argument(
        "--json", action="store_true", help="compact JSON, one response per line"
    )
    parser.add_argument(
        "--logs", action="store_true", help="show intervening device logs on stderr"
    )
    parser.add_argument("command", nargs="*", default=[])

    args = parser.parse_args()
    words = args.command or ["shell"]

    if args.count < 0:
        parser.error("--count cannot be negative")
    if words[0] == "watch" and words[1:] not in (
        [],
        ["read"],
        ["mass"],
        ["router"],
        ["reporting"],
    ):
        parser.error("watch accepts read, mass, router or reporting")

    return args, words


def main():
    args, words = parse_arguments()
    if words == ["ports"]:
        output(
            [
                {
                    "port": p.device,
                    "description": p.description,
                    "serial": p.serial_number,
                }
                for p in list_ports.comports()
            ],
            args.json,
        )
        return 0

    with open_without_reset(args.port, args.timeout) as link:
        client = Client(link, args.timeout, args.logs)

        if words == ["shell"]:
            shell(client, args.json)
        elif words == ["check"]:
            result = run_read_only_check(client, args.wait)
            output(result, args.json)
            return 0 if result["ok"] else 1
        elif words[0] == "watch":
            watch(
                client,
                words[1] if len(words) == 2 else "read",
                args.count,
                args.interval,
            )
        else:
            output(client.request(" ".join(words)), args.json)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(130)
    except (CommandError, OSError, ValueError, KeyError) as error:
        print(f"sen6x: {error}", file=sys.stderr)
        sys.exit(1)
