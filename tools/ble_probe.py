#!/usr/bin/env python3
# tools/ble_probe.py — PocketReef BLE bridge integration probe (Task A5).
# RED before the bridge is flashed (no peripheral), GREEN after.
#   pip install bleak ; python tools/ble_probe.py
import asyncio
import json
import sys
import time

from bleak import BleakScanner, BleakClient

NUS = "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
CMD = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"
OUT = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"
STAT = "6e400006-b5a3-f393-e0a9-e50e24dcca9e"

fails = []


def check(name, cond, extra=""):
    print(("PASS " if cond else "FAIL ") + name + ((" | " + extra) if extra else ""))
    if not cond:
        fails.append(name)


def last_match(lines, pred):
    for s in reversed(lines):
        if pred(s):
            return s
    return ""


async def await_reply(lines, pred, timeout_s):
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout_s:
        if any(pred(s) for s in lines):
            return True
        await asyncio.sleep(0.05)
    return False


async def reconnect_mode(dev):
    """One link at a time, and a link that notices it died: the first client
    drops WITHOUT a graceful disconnect (an ungraceful disappearance), waits
    past the supervision timeout, then reconnects. The second connect must
    succeed even if the board still holds the first handle.
    """
    lines.clear()
    c1 = BleakClient(dev, timeout=10.0)
    await c1.connect()
    await c1.start_notify(OUT, on_out)
    await c1.start_notify(STAT, on_stat)
    await asyncio.sleep(0.2)
    # no disconnect() here: the link drops as an ungraceful disappearance
    c1 = None
    await asyncio.sleep(6.0)

    async with BleakClient(dev, timeout=10.0) as c2:
        uuids = [s.uuid.lower() for s in c2.services]
        check("reconnect after ungraceful drop: services include NUS", NUS in uuids)
        await c2.start_notify(OUT, on_out)
        await c2.write_gatt_char(CMD, b"state\n")
        got = await await_reply(lines, lambda s: "hunger" in s, 5.0)
        check("reconnect -> clean state reply", got, last_match(lines, lambda s: "hunger" in s)[:90])


async def main():
    dev = None
    for attempt in range(3):
        found = await BleakScanner.discover(timeout=8.0, return_adv=True)
        for _addr, (d, adv) in found.items():
            uids = [u.lower() for u in (adv.service_uuids or [])]
            if NUS in uids or (d.name or "").startswith("PocketReef"):
                dev = d
                break
        if dev:
            break
    check("scan finds PocketReef", dev is not None, dev.address if dev else "no ad in 3x8s")
    if dev is None:
        print("BLE PROBE FAIL (2)")
        sys.exit(1)

    lines, stats = [], []

    def on_out(_c, data):
        lines.append(bytes(data).decode("utf-8", "replace"))

    def on_stat(_c, data):
        stats.append(bytes(data).decode("utf-8", "replace"))

    if "--reconnect" in sys.argv:
        await reconnect_mode(dev)
        if fails:
            print("BLE PROBE FAIL (%d)" % len(fails))
            sys.exit(1)
        print("BLE PROBE PASS (reconnect)")
        return

    async with BleakClient(dev, timeout=10.0) as client:
        uuids = [s.uuid.lower() for s in client.services]
        check("services include NUS", NUS in uuids)
        await client.start_notify(OUT, on_out)
        await client.start_notify(STAT, on_stat)

        # Review Focus 1: one command split across two writes
        await client.write_gatt_char(CMD, b"sta")
        await asyncio.sleep(0.05)
        await client.write_gatt_char(CMD, b"te\n")
        got = await await_reply(lines, lambda s: "hunger" in s, 5.0)
        check("split write 'sta'+'te\\n' -> show_state lines", got, last_match(lines, lambda s: "hunger" in s)[:90])

        lines.clear()
        await client.write_gatt_char(CMD, b"feed 2 224\n")
        got = await await_reply(lines, lambda s: "pellets at x" in s, 3.0)
        check("feed 2 224 reply", got, last_match(lines, lambda s: "pellets" in s)[:90])

        t0 = time.monotonic()
        while time.monotonic() - t0 < 3.0 and not stats:
            await asyncio.sleep(0.1)
        ok = False
        if stats:
            try:
                st = json.loads(stats[-1])
                ok = {"f", "hu", "pe", "rd", "ni", "al", "sd", "tr", "fps"} <= set(st)
            except Exception:
                ok = False
        check("1 Hz stat JSON has the pinned keys", ok, stats[-1][:90] if stats else "none in 3s")

    # Review Focus 2: a reconnect must not carry half-line residue
    lines.clear()
    async with BleakClient(dev, timeout=10.0) as c2:
        await c2.start_notify(OUT, on_out)
        await c2.write_gatt_char(CMD, b"state\n")
        got = await await_reply(lines, lambda s: "hunger" in s, 5.0)
        check("reconnect -> clean state reply", got, last_match(lines, lambda s: "hunger" in s)[:90])

    if fails:
        print("BLE PROBE FAIL (%d)" % len(fails))
        sys.exit(1)
    print("BLE PROBE PASS")


if __name__ == "__main__":
    asyncio.run(main())
