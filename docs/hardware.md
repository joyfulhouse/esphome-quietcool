# Hardware

## Boards

### LilyGO TTGO LoRa32 V2.1 (433 MHz) — reference

- ESP32 + onboard **Semtech SX1278** (SX127x) + SSD1306 OLED.
- The board this project was developed and physically verified on.
- Buy: <https://amzn.to/4vBvqOU>

### Heltec / HiLetgo ESP32 LoRa V3 (SX1262)

- ESP32-**S3** + **Semtech SX1262** (SX126x) + SSD1306 OLED (Vext-gated).
- Newer, cheaper, more available. Uses `legacy/quietcool-lora-v3.yaml`.
- Buy: <https://amzn.to/4wagWqi> (includes a 433–510 MHz antenna).

The V3 config reproduces the exact same radio profile (2-FSK, 2400 bps, ±10 kHz,
sync `2D D4`, variable length) via ESPHome's `sx126x` component, and it compiles.
The experimental C++ harness has [one V3.2 report](https://github.com/joyfulhouse/esphome-quietcool/issues/49)
with a two-speed fan and 58.6 kHz RX bandwidth. That does not validate the
legacy YAML, other revisions, three-speed fans or the battery circuit.

To run that bring-up and report results, follow
[v3-bringup.md](v3-bringup.md) with the flashable
[`quietcool-cpp-lora-v3-bringup.yaml`](../quietcool-cpp-lora-v3-bringup.yaml).

| Item | Assumption | Confidence |
| --- | --- | --- |
| Radio pins (CS 8, BUSY 13, DIO1 14, RST 12, SPI 9/10/11) | ESPHome catalog + community | High |
| TCXO 1.8 V + DIO2 RF switch | required for SX1262 module | High |
| OLED (SDA 17, SCL 18, RST 21) + Vext GPIO36 (active-low) | catalog | High |
| Status-LED polarity (GPIO35) | active-high on the V3.2 in #49 | Confirm per revision |
| VBAT ADC (GPIO1, enable GPIO37, ÷ 4.9) | community, untested | Medium |
| RX filter bandwidth (58.6 kHz) | nearest FSK-legal SX1262 value to the live-validated SX1278 50 kHz setting | Tune on bench |

Some later "V3.2" units add a front-end module needing extra GPIO drive for good
RSSI; the base V3 design does not. If receive is weak, that's the first thing to
check.

<sub>Amazon Associate store `joyfulhousegi-20`; the maintainers may earn from
qualifying purchases.</sub>

## Antenna

**Always connect a 433 MHz antenna before transmitting** — keying a LoRa PA into
an open port can damage it. The SX127x/SX1262 are the working transceivers here;
OOK/ASK bridges (Sonoff RF Bridge and similar) cannot reproduce this 2-FSK link.

## Receive bandwidth status

Receive bandwidth is an RX-only noise/selectivity setting; it does not alter the
2-FSK waveform transmitted to the fan.

| Target | Checked-in setting | Hardware status |
| --- | --- | --- |
| TTGO V2.1 / SX1278 public template | Explicit 50 kHz | Query/reply and confirmation verified on a real fan |
| V3 / SX1262 public template | Explicit 58.6 kHz (nearest FSK-legal value to 50 kHz) | C++ harness tested on one V3.2 (#49) |

The recovered 2400 bps, ±10 kHz-deviation signal occupies roughly 22 kHz by
Carson's rule, so 50 kHz leaves useful margin while admitting substantially
less noise than the old permissive 125 kHz default. The fixed controller
location that motivated the closed-loop work successfully decoded query
replies with the explicit 50 kHz SX1278 setting; the SX1262's FSK bandwidth
enum has no 50 kHz entry, so the V3 file uses 58.6 kHz (with 78.2 kHz as the
next-wider legal step if RX proves marginal on real hardware).

## Transmit timing and the task watchdog

Transmitting a frame is **synchronous and blocking**. The upstream SX127x driver
(`SX127x::transmit_packet`) busy-waits on the DIO0 "transmit done" line for up to
**4000 ms**, with no `yield` and no watchdog feed inside that spin. The ESP32
loop task carries a **5000 ms** task watchdog in panic mode, fed once per loop
iteration. A transmit that never completes therefore stalls the main loop for up
to ~4 s — degrading API responsiveness and OTA — while still leaving roughly a
**1 s margin** before the watchdog would fire. On its own, a single stuck
transmit is a liveness hiccup, **not** a reboot.

That 1 s margin is the whole safety story, and it rests on an invariant:

> **At most one synchronous transmit (≤ 4 s) per loop iteration, task WDT 5 s.**

`BurstTransmitter` upholds it: `send_next` issues exactly one `send_packet` per
call, and `poll()` calls `send_next` at most once per iteration — a three-frame
burst is spread across iterations, each subsequent frame gated behind
`kInterFrameGapMs`.

On ESPHome 2026.12 the driver can refuse a send immediately with `BUSY`
while it still holds a received packet for its own next loop (#61). A refusal
does not transmit or block. `BurstTransmitter` offers the same frame again on
a later iteration, still one offer per call, until one `kInterFrameGapMs` past
the time the frame was due; a refusal after that is a fault and goes through
the bounded radio recovery. A burst therefore stretches by at most
3 × 45 ms, and the gap after each frame is measured from when it actually
went out. If the held packet turns out to be OEM traffic, the core yields and
revokes the burst; a burst whose frame 1 is still waiting has nothing on air
and is dropped, never sent behind the OEM exchange. The release is not always
on the next loop: an SX126x whose held-packet read fails retries only after
200 ms (`RECEIVE_RETRY_INTERVAL_MS` upstream), so that case runs past the
allowance and ends in the bounded radio recovery. ESPHome still logs
`Packet send failed: ...` at WARN for each refusal, including ones this
component then sends successfully.

**For maintainers:** any change that issues *two* synchronous transmits in one
loop iteration, or lowers the watchdog below the transmit timeout, erases the
margin and converts the stall into a **panic reboot**. Do neither in this layer.
A real fix for the stall itself belongs upstream (a `yield`/`feed_wdt` inside the
DIO0 spin) or in configuration (a DIO0 timeout set well under the watchdog), both
out of scope for this component. See issue #13.

## Why not BLE?

QuietCool's *Smart* attic-fan line (`ATTICFAN*`) speaks JSON over BLE — a
completely different product and protocol. This project targets the **RF**
remote-controlled fans, which have no BLE.
