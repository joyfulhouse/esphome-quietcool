# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to
[Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.3.4-rc.1] - 2026-12-24

This preview fixes three state problems: a false Fan Confirmed Off (#68),
two controllers on one fan querying each other without end (#69), and a
controller stuck after a radio fault (#72). Two of the fixes change what you
see in Home Assistant; see Changed. **Nothing in this preview has run on
hardware.** It was tested only with host tests and simulation. v0.3.3 stays the
stable release.

### Changed

- **A two-speed fan that is newly found to be off is confirmed later.** After a
  restart or `Refresh Fan State`, for example, Fan Confirmed Off turns on about
  14-15 seconds after the query instead of within 1 second (#68). It now takes
  two answered queries: if the second reply is lost, the state stays Unknown
  until the next heartbeat. There is no added delay for three-speed fans, for
  Off commands sent from Home Assistant, or while Off is already confirmed.
- **Waking the wall switch repeatedly without changing anything can leave the
  state Unknown** (#69). After two recoveries, another wake that changes nothing
  leaves the state Unknown until the next heartbeat (every 5 minutes by default)
  or `Refresh Fan State`, which is accepted from about 30 seconds after the
  wake. The recovery after a switch press counts as one of the two. The limit
  ends 15 minutes after the last counted recovery. A press that changes the
  fan's state lifts it at once and recovers as before.

### Fixed

- A wall switch's Off that lands during a boot, manual or heartbeat query can
  no longer turn on Fan Confirmed Off by itself (#68, #70). On a two-speed fan
  the switch's Off and the fan's reply are the same bytes, so the controller
  now asks once more.
- Two controllers paired to the same fan no longer query each other without end
  (#69, #71). Each took the other's status query for a wall-switch wake. After
  two recoveries in a row without a change of the fan's state, a controller now
  waits for its next heartbeat, for a changed state, or for 15 minutes.
- A radio fault during the last attempt of a fan command no longer leaves the
  controller waiting for a retry it is not allowed to send (#72, #73). In that
  state it sent no heartbeats and ignored `Refresh Fan State` until the next
  command or wall-switch use. The command now ends as `exhausted`, and the next
  heartbeat finds the fan's real state.

### Known limitations

- Use one controller per fan. With two, the state can still be Unknown for
  minutes at a time, because each heartbeat of one controller looks like a
  switch wake to the other.
- If Off is already confirmed and the controller then misses both the wake and
  the command that start the fan, Fan Confirmed Off stays on until a query
  finds the fan running, usually the next heartbeat.

### Upgrade and rollback

Change every version reference (external component and remote assets) to
`v0.3.4-rc.1`, clean the build files and rebuild. Pairing and the stored speed
capability are kept. To roll back, return every reference to `v0.3.3`.

## [0.3.3] - 2026-12-23

The first stable release that builds on ESPHome 2026.12. It collects the
v0.3.3 previews, described in full below, and fixes the one problem found in
the rc.4 field retest. This section compares with v0.3.2.

### Added

- Two opt-in diagnostics, `Diagnostic Timeline` and `Fan Speed Band`, for
  field reports (#40, #46, #50).
- An experimental bring-up configuration and guide for the Heltec V3
  (SX1262), contributed by @huntermccallum (#49, #51).

### Fixed

- Builds on ESPHome 2026.12, which v0.3.2 does not (#59). ESPHome 2026.12
  can refuse a send while a received packet is waiting; the controller waits
  briefly and offers the frame again before it falls back to a radio reset
  (#61).
- The controller no longer queries the fan about 4 seconds after a wall
  switch wakes, which could make the fan miss the switch's command. It waits
  for 11 seconds of quiet (#40, #50, #54, #56).
- During recovery after wall-switch use, the switch's own frames are no longer
  published as the fan's state, including a false Fan Confirmed Off (#50, #54,
  #56). See the known limitations for the case that remains.
- Using the wall switch twice in a row, for example to start the fan and then
  change its speed, could leave the state Unknown until the next heartbeat
  (5 minutes by default). This was found in the rc.4 field retest. A wake
  heard after the first recovery query now gets both queries of its own (#50).
- `Timer Remaining` survives a matching heartbeat reply (#41, #52).
- Forgetting a fan or learning a different one clears the remembered speed
  (#32, #55).
- The full-OLED configuration can be used from the ESPHome Device Builder by
  pointing `assets_root` at the release (#44, #45).

### Changed

- After the wall switch is used, the fan state is Unknown for longer: about
  26 seconds after the last press on a two-speed fan, because the state is
  published only when two queries agree. A missed reply can still leave it
  Unknown until the heartbeat.

### Known limitations

- A false Fan Confirmed Off is still possible, though unlikely: the
  controller must miss the switch's wake, the switch's Off must arrive within
  about a second of one of the controller's own transmissions outside
  recovery (usually a heartbeat), and the fan must miss that Off. Heartbeats
  correct it, usually within two intervals (#68).
- Two controllers paired to the same fan hear each other's status queries as
  wall-switch wakes. They can keep querying in turn, and the state is then
  Unknown most of the time. v0.3.2 does this too. Use one controller per fan
  (#69).

### Hardware status

- Tested on rc.4 by a user with one Heltec V3.2 and a two-speed fan, on
  ESPHome 2026.12.2: all 7 slow wall-switch presses were accepted (6 of 10
  on earlier firmware), there was no false Confirmed Off, and commands from Home Assistant
  were confirmed.
- Not tested on hardware: the fix for using the switch twice in a row (host
  tests replay the reported sequence); the wall-switch changes on a
  three-speed fan or on the TTGO LoRa32 (#40); the `Timer Remaining` change
  (#41).
- The V3 remains experimental. On a V3.2 the battery reading is 0 V, because
  GPIO37 is active-high on that board and the V3 configurations assume
  active-low (#49).

### Upgrade and rollback

Change every version reference (external component and remote assets) to
`v0.3.3`, clean the build files and rebuild. Pairing and the stored speed
capability are kept. To roll back, return every reference to `v0.3.2`, which
needs ESPHome 2026.11.x or earlier.

## [0.3.3-rc.4] - 2026-12-18

This preview stops ESPHome 2026.12's send refusals from resetting the radio
(#61). It also adds two opt-in diagnostics that make the pending field
reports for the wall switch and recovery query (#40, #50) and the speed band
(#46) one copy-paste. Field confirmation of the timer and wall-switch
changes from rc.1 to rc.3 is still pending. The stable Builder pin stays at
v0.3.2, which builds only on ESPHome 2026.11.x or earlier.

### Added

- `Diagnostic Timeline`, an opt-in text sensor for the wall-switch and
  recovery-query reports (#40, #50). It shows the most recent events in one
  line that can be pasted as is, each with its uptime in seconds: a heard
  `66 66` wake, heard state frames (marked when the controller was listening
  for a reply to its own transmission), the controller's transmissions by reason
  (`tx rq` for the recovery query), and Fan Confirmed Off changes. It holds no
  sender ID or network details. Each entry is also logged at DEBUG under
  `quietcool.timeline`. It is disabled by default in Home Assistant in
  `quietcool-cpp-lora32.yaml`, and a configuration that does not declare it
  does no timeline work.
- `Fan Speed Band`, an opt-in text sensor for #46: the speed capability
  beside the speed count the fan entity lists to Home Assistant and HA's
  percentage step, e.g. `capability 3, listed 3, step 33.33%`.

### Fixed

- On ESPHome 2026.12, a send the radio refuses because a received packet is
  still waiting (`Packet send failed: radio busy` in the log) no longer resets
  the radio (#61). The same frame is offered again on a later loop, once the
  radio has delivered that packet, so the packet is kept instead of being
  discarded by the reset. Each frame may wait at most one inter-frame gap
  (45 ms) past its due time; if the radio is still busy, the existing
  bounded radio recovery runs as before. Frames that went out are never
  repeated, and on-air frames stay at least 45 ms apart. If the waiting
  packet is the OEM remote's, the controller yields to it as before and the
  unsent burst is dropped rather than sent behind it. The log shows
  `TX burst sent after N busy refusal(s)` when a burst went out after
  waiting; ESPHome's own `Packet send failed` WARN line still appears for
  each refusal. Offline host tests only; not measured on hardware. ESPHome
  2026.11 and earlier never report busy and are unaffected.

### Upgrade and rollback

Change every `v0.3.3-rc.3` reference (external component and remote assets)
to `v0.3.3-rc.4`, clean the build files and rebuild. This preview was
compiled on ESPHome 2026.12.1 only. The new radio code is behind the same
2026.12 version check as rc.3's, so 2026.7 through 2026.11 are expected to
build as they did with rc.3, but they were not compiled for it. The two new
text sensors are declared, disabled
in Home Assistant, in `quietcool-cpp-lora32.yaml`. If you use your own YAML,
add them only if a maintainer asks:

```yaml
text_sensor:
  - platform: quietcool
    controller_id: quietcool_controller
    kind: event_timeline
    name: "Diagnostic Timeline"
  - platform: quietcool
    controller_id: quietcool_controller
    kind: speed_band
    name: "Fan Speed Band"
```

To roll back, return every reference to `v0.3.3-rc.3`, which builds on the
same ESPHome versions, or to `v0.3.2` with ESPHome 2026.11.x or earlier.
Keep the previous configuration and build available.

## [0.3.3-rc.3] - 2026-12-17

This preview fixes builds on ESPHome 2026.12. It carries the timer and
wall-switch changes from rc.1 and rc.2, and their field confirmation is
still pending. The stable Builder pin stays at v0.3.2, which builds only
on ESPHome 2026.11.x or earlier.

### Fixed

- Builds failed on ESPHome 2026.12 (first seen on 2026.12.1). ESPHome
  2026.12 passes the received packet to `on_packet` as `esphome::ByteView`
  instead of `std::vector<uint8_t>`, which broke `quietcool.on_packet`
  (`'play' marked 'override', but does not override`). It also renamed the
  SX127x/SX126x transmit result codes (`NONE` is now `SX127X_ERROR_NONE`),
  which broke the radio adapters. Both now build on ESPHome 2026.7 through
  2026.12 from the same configuration, with no change on 2026.11 and
  earlier. On 2026.12, ESPHome itself refuses a send while a received
  packet is still waiting to be delivered (`Packet send failed` in the
  log). Earlier versions overwrote that packet. Such a refusal takes the
  existing bounded radio-recovery path: the radio is reconfigured and the
  query or command is retried, or the state goes Unknown. It does not
  silently drop the command, and nothing has been measured on hardware yet.

### Upgrade and rollback

On ESPHome 2026.12, v0.3.2 and v0.3.3-rc.2 do not build. Either pin
`v0.3.3-rc.3` for the external component and the remote assets, or keep
v0.3.2 and stay on ESPHome 2026.11.x. To test, change every reference to
`v0.3.3-rc.3`, clean the build files and rebuild. To roll back to v0.3.2,
return every reference to `v0.3.2` and build with ESPHome 2026.11.x or
earlier. That version lacks the timer, recovery and 2026.12 changes. Keep
the previous configuration and build available.

## [0.3.3-rc.2] - 2026-12-14

This preview includes the timer change from rc.1. Field confirmation for
the timer and wall switch is still pending. The stable Builder pin stays
at v0.3.2.

### Added

- An experimental Heltec V3 bring-up configuration, guide and report
  template for SX1262 boards, contributed by @huntermccallum (#49, #51).
  The V3.2 report covers one setup on earlier firmware.

### Fixed

- Recovery now waits for 11 seconds of quiet after OEM activity to give
  delayed wall-switch presses room. Partial or conflicting evidence can
  leave the fan state unknown. A late running report can invalidate
  pending Off evidence, and duplicate wake frames no longer refill a
  spent recovery cycle (#40, #50, #54, #56). RF delivery remains unverified.
- Forgetting a fan or learning a different sender clears the remembered
  speed along with the speed capability (#32, #55).
- A matching heartbeat reply preserves the original local timer countdown
  and expiry. Remote activity still invalidates it (#41, #52).
- The full-OLED config (`quietcool-cpp-lora32.yaml`) could not be used from
  the ESPHome Device Builder: its font and fan bitmaps resolve through
  `${assets_root}` (default `"."`, the Builder's own config directory), and a
  `github://` component source does not bring `fonts/`/`images/` along, so
  validation failed with `Could not find file
  '/config/esphome/fonts/materialdesignicons-webfont.ttf'` (#44). No firmware
  change was needed: `font` and `image` download `https://` paths, so Builder
  users point `assets_root` at the release's raw-GitHub URL. INSTALL.md §1 and
  the config's header now document this, and a test checks that every display
  asset is referenced through `${assets_root}` so the one override covers all
  of them (#45).

### Upgrade and rollback

For an opt-in test, use `v0.3.3-rc.2` consistently for the external component,
configuration and remote assets, then clean the build files and rebuild.
Return all references to `v0.3.2` and rebuild to roll back. That version
lacks the timer and recovery changes above. Keep the previous configuration
and build available. No hardware retest is needed in unsuitable conditions.

## [0.3.2] - 2026-12-09

### Fixed

- A 3-speed fan could drop to two listed speeds (LOW/HIGH, Medium missing in
  Home Assistant and on the OLED) until the controller was restarted, while
  `Fan Speed Capability` read 3 (#46). The paired wall remote's command
  frames carry marker bits `10`, which is also the encoding of a 2-speed
  capability, and they are sent under the sender ID the controller is bound
  to. Only the controller's *own* echo was down-ranked (#31), so remote
  bursts overheard in passive observation, or in the recovery-query window
  the remote's activity arms, were taken as full-weight proof of a 2-speed
  fan. Every command-shaped frame is now weak capability evidence in every
  receive context: it can teach a fan whose band is still unknown, but never
  lower one already known. Swapping in a 2-speed fan under the same remote ID
  therefore needs Forget + Learn.
- A single corrupted fan reply could re-teach the speed capability (#46).
  Matching state bytes are the protocol's only integrity check, and a reply
  with bit 6 or 7 lost in both bytes is a valid frame naming a different
  capability; one such frame completing a consensus was enough to store it.
  A fan-reported capability must now be carried by at least two independent
  frames of a consensus, and outnumber any other, before it can change a
  capability that is already known. A single frame still teaches a fan whose
  band is unknown.

### Changed

- The listed speed band is no longer latched until reboot. It still never
  widens while a Home Assistant API client is connected (HA caches the speed
  count per connection), but it is re-derived from the confirmed capability
  whenever no API client is connected, so any narrowing is corrected at the
  next reconnect instead of needing a manual restart (#46). Builds with MQTT
  keep the until-reboot latch. Band changes are logged at INFO under
  `quietcool.fan`.

## [0.3.1] - 2026-11-01

### Fixed

- ESPHome Device Builder / `github://` installs failed to compile with
  `quietcool/esphome/quietcool_component.h: No such file or directory`
  (#42). ESPHome copies only the top-level C++ files of an external
  component, and all of this component's C++ lives in subdirectories; the
  tree reached the build only through an `esphome: includes:` bridge, which
  accepts local paths only. The component now copies its
  `core/`/`ports/`/`radio/`/`esphome/` tree into the build itself (pruning
  stale files), so it is self-contained however it is sourced. The bridge is
  removed from the repo's configs, so CI's `esphome compile` now exercises the
  same path as a Builder install. Local wrapper configs that still carry the
  bridge keep working (it copies identical files), but can drop it.

## [0.3.0] - 2026-08-17

### Added

- Passive remote-state synchronization: OEM remote key-presses overheard on
  air now update the confirmed fan state, with verification queries and
  passive-evidence consensus guarding against misclassification (#37).
- Periodic heartbeat queries with deterministic jitter: the controller
  re-confirms the fan's true state every few minutes, so any missed RF
  evidence self-corrects without operator action (#37).
- SX127x RX watchdog in `quietcool-cpp-lora32.yaml`: the FSK packet engine
  can wedge in variable-length mode when a truncated burst tail or corrupted
  length byte starts a phantom packet, leaving the radio deaf until the next
  transmit. A guarded 5-second interval now re-arms RX (standby → rx)
  whenever the radio has neither delivered nor transmitted recently,
  bounding any wedge to seconds. Diagnosed on a production unit that
  reliably heard the first burst after each transmit and then nothing.

### Fixed

- Passive-epoch response handling: incomplete or abandoned passive responses
  now recover instead of stalling the confirmation state machine; stale
  passive ambiguity and expired responses are cleaned up at epoch
  boundaries.
- Passive evidence and response consensus are isolated from each other, so
  abandoned observations publish their authority loss instead of leaking
  into later epochs.
- Terminal OEM recovery re-arms after passive activity.
- Heartbeat scheduling survives degradation and passive-sync interleavings.

## [0.2.0] - 2026-08-02

### Added

- Fan timer select entity: every option transmits; a duration starts the fan
  (at LOW if stopped), `None` runs continuously and restarts a fan whose
  timer expired.
- Eight diagnostic entities (TX/RX counters, last frames, confirmed state,
  speed capability, remote sender id, and a controller fault latch).
- Programmed-duration deadline: the timer's expiry is tracked and persisted
  so a scheduled stop survives reboots.

### Fixed

- Fault sensor publishes its healthy state at boot, so an unfaulted
  controller reads "no fault" instead of Unknown (#35).
- `setup()` bails out on mid-drain degradation instead of re-entering a core
  already declared broken (#35).
- Fifteen adversarial-review hardening rounds covering delivery ordering,
  press supersession, expiry-bound rebuilds, publish cadence, and
  persistence gates.

## [0.1.0] - 2026-07-27

### Added

- Initial release of the C++ confirmation-core ESPHome external component:
  RF frame codec, command transactions with confirmation, learn/forget
  provisioning with NVS persistence, burst transmitter, and the TTGO LoRa32
  reference configuration with OLED status display.
- Replaces the legacy YAML-only build (retained under `legacy/`).

[Unreleased]: https://github.com/joyfulhouse/esphome-quietcool/compare/v0.3.4-rc.1...HEAD
[0.3.4-rc.1]: https://github.com/joyfulhouse/esphome-quietcool/compare/v0.3.3...v0.3.4-rc.1
[0.3.3]: https://github.com/joyfulhouse/esphome-quietcool/compare/v0.3.2...v0.3.3
[0.3.3-rc.4]: https://github.com/joyfulhouse/esphome-quietcool/compare/v0.3.3-rc.3...v0.3.3-rc.4
[0.3.3-rc.3]: https://github.com/joyfulhouse/esphome-quietcool/compare/v0.3.3-rc.2...v0.3.3-rc.3
[0.3.3-rc.2]: https://github.com/joyfulhouse/esphome-quietcool/compare/v0.3.2...v0.3.3-rc.2
[0.3.2]: https://github.com/joyfulhouse/esphome-quietcool/compare/v0.3.1...v0.3.2
[0.3.1]: https://github.com/joyfulhouse/esphome-quietcool/compare/v0.3.0...v0.3.1
[0.3.0]: https://github.com/joyfulhouse/esphome-quietcool/compare/v0.2.0...v0.3.0
[0.2.0]: https://github.com/joyfulhouse/esphome-quietcool/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/joyfulhouse/esphome-quietcool/releases/tag/v0.1.0
