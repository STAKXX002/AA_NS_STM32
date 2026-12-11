# AA_STM - Active Alignment firmware (STM32F446RE Nucleo)

Four lead-screw actuators operating in a switch-driven 3-stage sequence (`P13 = {A1, A3}`, `P24 = {A2, A4}`) with no position tracking, step counting as position, or intermediate stops.

## Layout

| Path | Role |
|------|------|
| `Core/Src/axis.c` | TIM3 100 us ISR: step pulses, time-based ramp, **endstop sampling + immediate halt**; pin table |
| `Core/Src/alignment.c` | switch-driven 3-stage sequence (`NEXT`, `ZERO`, `STAGE`, `POS`) and supervision |
| `Core/Src/commands.c` | UART command parser (115200 8N1 across `USART2`, `UART5`, and `USART3` service port) |
| `Core/Src/system.c` | global fault latch; any fault stops **all** axes and disables drivers |
| `Core/Inc/aa_config.h` | tunables (step timing, ramp, debounce, supervision timeouts, endstop polarity) |
| `host_tests/` | PC-side logic tests of the real firmware modules (`./host_tests/run.sh`, needs only gcc) |
| `simulation/` | Renode + pytest (needs the Simulation build) |

## Stages (computed from debounced limit switches)

- `STAGE 0`: all four axes (`A1`, `A2`, `A3`, `A4`) on `MAX`
- `STAGE 1`: `A1`, `A3` on `MIN` and `A2`, `A4` on `MAX`
- `STAGE 2`: all four axes on `MIN`
- `STAGE UNKNOWN`: any other switch combination

## Commands

| Command | Effect |
|---------|--------|
| `NEXT` | advance along the cycle (`0 -> 1` moves `A1,A3` to MIN; `1 -> 2` moves `A2,A4` to MIN; `2 -> 0` moves all four to MAX); requires known stage (`NO STAGE` if `UNKNOWN`) |
| `ZERO` | run all four axes to `MAX` from any non-fault state (`STAGE 0 READY` immediately if already at stage 0) |
| `STAGE` | query current switch-derived stage (`STAGE 0\|1\|2\|UNKNOWN`); never moves anything |
| `POS` | print current stage line, then `A<n> MIN\|MAX\|MID` per axis from the switches |
| `STOP` | stop everything (all axes + hatch) and disable drivers; not a fault |
| `RST` | clear a fault, stop everything, re-enable drivers, and print `RST` + current stage line |
| `OPEN` / `CLOSE` | hatch; refused (`BUSY`) while any axis is running (`NEXT` and `ZERO` are likewise refused while the hatch is busy) |
| `ON` / `OFF` | light relay |
| `BUILD` | print the firmware build banner line (`AA_BUILD: <describe>`); works in all states without moving anything |

Supervision faults (`STAGE_TIMEOUT_MS`, `PAIR_SKEW_TIMEOUT_MS`, `RELEASE_TIMEOUT_MS`, or `MIN` + `MAX` `SWITCH CONFLICT` on the same axis) latch a fault: every driver is disabled until `RST`.

## First bring-up checklist

1. Confirm endstop polarity: `POS` should show `A<n> MID` with switches released and `MIN` or `MAX` when pressed.
2. If an actuator moves the wrong way, set `dir_invert` for that axis in `Core/Src/axis.c`.
3. Verify `STAGE` shows `STAGE 0` when all four carriages sit on `MAX`, then run `NEXT` / `ZERO` at low driver current first.
4. Check the NEMA 23 driver's current limit before running under load.

## Build / test

    cmake --preset Release && cmake --build --preset Release      # flash build (watchdog on)
    cmake --preset Simulation && cmake --build --preset Simulation
    ./host_tests/run.sh                                           # fast logic tests, no hardware
    cd simulation && pytest                                       # Renode tests

## Releases and OTA

Annotated `vX.Y.Z` tags trigger GitHub Actions to build `Release`, emit `firmware.bin` + `manifest.json`, and sign the manifest with `minisign`.

- OTA wiring, ROM bootloader procedure, and safety checklist: [docs/ota.md](docs/ota.md)
- Release signing key setup and verification instructions: [release/README.md](release/README.md)
