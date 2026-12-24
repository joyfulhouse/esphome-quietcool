# HiLetgo / Heltec ESP32 LoRa V3 (SX1262): hardware bring-up guide

This guide tests the V3 port on real hardware and collects evidence the
maintainers can act on. It works through every "not yet verified" item in
[hardware.md](hardware.md) and then the full closed-loop fan behaviour that is
already verified on the SX1278 reference board.

You record results in [v3-bringup-report.md](v3-bringup-report.md) as you go,
then attach that file and the saved logs to a GitHub issue.

**Firmware:** [`quietcool-cpp-lora-v3-bringup.yaml`](../quietcool-cpp-lora-v3-bringup.yaml)
is the C++ build with the same radio block as
`quietcool-cpp-example-sx126x.yaml`, plus Wi-Fi/API/OTA, all diagnostics turned
on, an RX log tap (bytes, RSSI, SNR), and one test entity for each
uncertain pin. Test entities are named `Test: …`.

**Experimental, not a safety interlock.** [Report #49](https://github.com/joyfulhouse/esphome-quietcool/issues/49)
tested one V3.2 and a two-speed fan on `v0.3.1`, with a shorter check on
`b0d3fc5`. It found missed wall-switch commands and a false `Fan Confirmed Off`
([#50](https://github.com/joyfulhouse/esphome-quietcool/issues/50)). Check the
physical fan, not just Home Assistant. Do not rely on the reported Off state
to close windows or operate other equipment.

---

## 0. Before you start

You need:

- The V3 board, with the **433 MHz antenna screwed on before it is ever
  powered**. Powering the radio with no antenna can damage the PA.
- A USB **data** cable. Most V3 units have a CP210x USB-serial chip, so
  Windows and macOS may need the Silicon Labs CP210x driver.
- The QuietCool fan and its working **OEM remote**.
- An open window or door whenever the fan may run. A whole-house fan can
  pull exhaust back down a flue.
- Optional: a multimeter and a 1S LiPo with the board's JST connector, for the
  battery test.
- A computer with Python 3.13 (as used in CI).

Set up the checkout once:

```bash
git clone https://github.com/joyfulhouse/esphome-quietcool.git
```

```bash
cd esphome-quietcool
```

```bash
python3 -m venv .venv && .venv/bin/pip install 'esphome>=2026.7.0'
```

```bash
cp -n secrets.yaml.example secrets.yaml
```

Edit `secrets.yaml`: set `wifi_ssid` and `wifi_password`, then replace the
three `quietcool_lora_v3_*` values. Generate the API key with:

```bash
openssl rand -base64 32
```

Make a folder for evidence. Every log in this guide is saved there:

```bash
mkdir -p bringup-logs
```

Record `.venv/bin/esphome version` in the report.

---

## 1. Identify the board

1. Take a clear photo of **both sides** of the board. Make sure the silkscreen
   version (`V3`, `V3.1`, `V3.2`…) and the radio module markings are readable.
   Some V3.2 units add an RF front-end module, so the version matters.
2. Plug in USB (antenna already on) and read the chip details:

   ```bash
   .venv/bin/python -m esptool flash-id 2>&1 | tee bringup-logs/00-esptool.log
   ```

   Expect `ESP32-S3` and an 8 MB flash. If esptool cannot connect, hold
   **PRG**, tap **RST**, release **PRG** and run it again.

---

## 2. Build and flash over USB

```bash
.venv/bin/esphome run quietcool-cpp-lora-v3-bringup.yaml 2>&1 | tee bringup-logs/01-first-boot.log
```

Choose the USB serial port when asked. Leave it running for **about 60
seconds** after boot so the full config dump is captured, then press Ctrl-C.
If the USB flash succeeds but the log is blank, a CP210x bridge may be
connected to UART0 while ESPHome logs to USB Serial/JTAG. Use the Wi-Fi
logs command below after the device joins the network and save the output
alongside the USB log.

**Pass:**

- Build finishes with `Successfully compiled program`.
- The board boots and joins Wi-Fi (`WiFi Connected`, IP address shown).
- The `SX126x:` config block appears with CS 8, BUSY 13, RST 12, DIO1 14 and
  frequency 433.92 MHz.
- **No** `Unsupported chip version`, `Wait busy timeout` or
  `component … marked as failed`. The first means the SPI pins or radio power
  are wrong. The second means the BUSY pin or the TCXO setting is wrong.
- **No** `QuietCool controller degraded`.

Then adopt the device in Home Assistant (Settings → Devices & Services →
ESPHome) with your V3 API key. From now on, stream logs over Wi-Fi with:

```bash
.venv/bin/esphome logs quietcool-cpp-lora-v3-bringup.yaml --device quietcool-lora-v3.local
```

Use the IP address instead if mDNS doesn't resolve.

---

## 3. Board peripherals (the PIN CONFIDENCE items)

These tests do not request fan commands. A previously paired board may
still send status queries: a zero seed does not erase a saved remote ID.

| # | Test | How | Expected |
| --- | --- | --- | --- |
| 3a | I2C / OLED found | Search `01-first-boot.log` for the I2C scan | `Found device at address 0x3C` |
| 3b | OLED + Vext | Look at the screen | A white outline with a filled square that jumps left/right every second |
| 3c | Status LED polarity | Toggle `Test: Onboard LED (GPIO35, non-inverted)` in HA | Write down whether **ON lights the LED** (active-high) or **OFF lights it** (active-low) |
| 3d | PRG button | Hold the **PRG** button | `Test: PRG Button (GPIO0)` reads On while held, Off when released |
| 3e | VBAT ADC, no battery | No LiPo attached; read `Test: VBAT ADC Raw (GPIO1)` | Record the value (likely near 0 V, or noise) |
| 3f | VBAT ADC, battery | Attach the LiPo. Measure the cell with a multimeter. Read raw and `Battery Voltage (x4.9)` | `Battery Voltage (x4.9)` within ~0.1 V of the multimeter. Raw ≈ cell ÷ 4.9 |
| 3g | VBAT enable polarity | With the battery attached, turn `Test: VBAT ADC Enable (GPIO37)` off, wait 20 s, then on again | Raw drops to ~0 V when off and recovers when on. If it's the other way round, the enable pin is active-high |

Take a photo of the OLED for 3b. If the screen stays blank, the log will show
whether the I2C scan found nothing (Vext/power) or the display failed to set
up (reset pin).

---

## 4. Passive receive (no transmit)

Use an **unprovisioned** board for this step. Check that `Remote Sender ID`
is unset and `TX Count` is zero after boot. If already paired, skip this
step or use a fresh test board rather than erasing a working pairing.
Start a log capture:

```bash
.venv/bin/esphome logs quietcool-cpp-lora-v3-bringup.yaml --device quietcool-lora-v3.local 2>&1 | tee bringup-logs/04-passive-rx.log
```

1. Put the board **in the place you intend to install it**.
2. Press a real speed button (e.g. Low, then Off) on the **OEM remote**,
   about five times, a couple of seconds apart. Write down which buttons you
   pressed, in order, with rough times.
3. Every received frame produces a line like:

   ```
   [qc.rx] RX #12: 6 bytes rssi=-71.5 dBm snr=… dB: CB.xx.xx.xx.yy.yy
   ```

4. Repeat from **next to the fan** and from **across the room**.

Record in the report: lines per press, frame lengths, the RSSI range at each
distance, and the `RX Valid Count` / `RX Rejected Count` values.

**Pass:** each press produces `[qc.rx]` frames beginning `CB` (remote/fan). `TX Count` stays **0**, because the controller is
unprovisioned and has no reason to transmit. `RX Valid Count` / `RX Rejected Count` may stay **0** here: on v0.3.1 they only
count once a remote is learned (step 5), so judge reception from the `[qc.rx]` lines.

**If RX is weak or missing** (few frames, many rejects, RSSI near −110 dBm):

1. Check the antenna is screwed fully onto the right connector.
2. Rebuild with the next wider filter and repeat this section, saving the log
   as `04b-passive-rx-78k.log`:

   ```bash
   .venv/bin/esphome -s rx_bandwidth 78_2kHz run quietcool-cpp-lora-v3-bringup.yaml
   ```

3. Report both results. A V3.2 board with weak RX is worth flagging, since
   hardware.md names that as the first suspect.

---

## 5. Learn the remote (pairing)

Follow [INSTALL.md §4](../INSTALL.md#4-pair-with-your-fan-learn-mode). Capture
the log as `05-learn.log`.

1. Press **Learn Remote ID** in HA.
2. Straight away, press a real speed button on the OEM remote about
   **three times, ~1 s apart**, within 60 s, while the fan is running.

**Pass:** `Remote Sender ID` shows `0xCB……` and survives a reboot with the
`Restart` button. DEBUG logs may show only `Learn window opening` (#49);
do not require intermediate learn-state log lines.

From here on the unit is **provisioned**. Shortly after every boot it sends one
non-energizing `66 66` status query, then heartbeats roughly every 5 minutes.

---

## 6. Manual status query (non-energizing)

Capture as `06-refresh.log`. Press **Refresh Fan State**.

**Pass:**

- `TX Count` goes up (one query burst).
- `[qc.rx]` lines follow within about a second: the fan's six-byte reply.
- `Fan State Known` → On, `Fan Evidence Source` = `manual_query`, and
  `Last Confirmed Fan State` matches what the fan is actually doing.
- If the fan is off, `Fan Confirmed Off` → On.

If a two-speed fan is off and that was not already confirmed, the controller
asks a second time (#68): expect two query bursts, the results after about
14-15 seconds, and `Fan Evidence Source` = `recovery_query`.

A query **cannot start the fan**. If the fan changes state at this step, stop
and report it straight away.

---

## 7. Closed-loop commands (energizing)

**Open a window first.** Capture as `07-commands.log`. Wait for each step to
settle (≈10 s) before the next. For each step, record what the fan **physically**
did, `Command Confirmation Status`, `Last TX Command`, and `TX Count`.

| Step | Action in HA | Expected physical result | Expected status |
| --- | --- | --- | --- |
| 7a | Fan → Low | Runs at low | `confirmed` |
| 7b | Fan → High | Runs at high | `confirmed` |
| 7c | Fan → Medium (only if `Fan Speed Capability` = 3) | Runs at medium | `confirmed` |
| 7d | Fan → Off | Stops | `confirmed`, `Fan Confirmed Off` On |
| 7e | `Fan Timer` → 1 hour | Starts at Low | `confirmed`, `Timer Remaining` ≈ 60 |
| 7f | Fan → Off | Stops | `confirmed` |
| 7g | Press Off three times quickly | Stays off | Record timing and TX count; equivalent requests join an active transaction, but a later press can start another (#49) |

Also record the value of `Fan Speed Capability` (2 or 3) and whether the
listed speeds in HA changed to match.

---

## 8. Coexistence with the OEM remote

Capture as `08-oem.log`. With the fan off, press **Low** on the OEM remote, then **Off**. On a two-button wall switch (e.g. IT-RFSWITCH-01: TIME cycles 1–12 h → On → Off, SPEED toggles H/L),
press TIME once to start the fan, SPEED once, then TIME until it reaches Off. These switches wake on the first press, so allow a few seconds per step.

**Pass:** the fan obeys every remote press. `Last TX Command` does not change;
`TX Count` may rise for non-energizing recovery or heartbeat queries. Compare
the physical fan with `Fan State Known` and `Fan Confirmed Off`. Record missed
presses, any disagreement and how long unknown state lasts. Do not assume a
recovery query always succeeds.

---

## 9. Soak (24 hours)

Leave it running at the install location for at least 24 hours, with the
5-minute heartbeat on. Then record:

- `Uptime` (should be about 24 h, so no reboots) and `Reset Reason`
- `Controller Fault` (must be Off)
- `Loop Stack Min Free` (lowest value seen) and `Heap Free`
- `TX Count`, `RX Valid Count`, `RX Rejected Count`
- How many heartbeat queries got a reply. The HA history of
  `Fan State Known` should stay On.

Export the HA history graphs for those entities as screenshots if you can.

---

## 10. Report it

1. Fill in every section of [v3-bringup-report.md](v3-bringup-report.md).
2. Open an issue at
   <https://github.com/joyfulhouse/esphome-quietcool/issues> titled
   `V3 (SX1262) hardware bring-up report`.
3. **Review and redact before sharing.** Check logs, screenshots, photos and
   the report for credentials, SSIDs, IP and MAC addresses, device IDs and
   any other private information. Keep the original logs local.
4. Paste the redacted report as the issue body. Attach only reviewed copies
   of the board and OLED photos and the relevant logs.
