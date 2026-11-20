# Active Root of Trust (ARoT) for Microcontrollers

This repository contains the implementation of an Active Root of Trust (ARoT) for ARM Cortex-M microcontrollers, as described in the accompanying paper. The ARoT guarantees execution of trusted code when specific interrupts are triggered, enabling recovery of compromised devices without requiring a reboot.

## Overview

The system consists of two separate binaries running on a single microcontroller:

- **Active Root of Trust (ARoT)**: A privileged firmware component that handles interrupts, manages transitions between privileged and unprivileged execution, and can initiate recovery actions such as firmware updates.
- **Application (App)**: An unprivileged firmware component that runs in thread mode using the process stack pointer (PSP). The App cannot directly access privileged memory or peripherals protected by the MPU.

The Memory Protection Unit (MPU) separates privileged (ARoT) and unprivileged (App) memory regions. When an interrupt occurs, the processor switches to handler mode (always privileged), giving the ARoT control. The ARoT can then handle the interrupt itself, forward it to the App's unprivileged handler, or take full control for recovery operations.

For demonstration purposes, a minimal firmware updater is included. It implements transport integrity protections based on a pre-shared symmetric secret, but does not implement signed firmware images or version control.

## Hardware Requirements

- **Board**: ST NUCLEO-L476RG development board
- **MCU**: STM32L476RG (ARM Cortex-M4, 80 MHz, 1 MB Flash, 128 KB SRAM)
- **Debugger**: On-board ST-Link V2-1 (SWD)

## Software Requirements

- **Cross-compiler**: `arm-none-eabi-gcc`
- **Build system**: CMake >= 3.24, Ninja
- **Flash tool**: OpenOCD (with ST-Link support)
- **Python 3** with `pyserial` (for evaluation/measurement scripts)

## Repository Structure

```
.
├── active-rot/              # ARoT firmware (privileged component)
│   ├── CMakeLists.txt
│   ├── Src/                 # Source files (main.c, transition_handler.c, uart_handler.c, ...)
│   ├── Inc/                 # Headers
│   ├── Drivers/             # ST HAL & CMSIS (Apache-2.0)
│   └── STM32L476RGTX_FLASH.ld
├── app/                     # Application firmware (unprivileged component)
│   ├── CMakeLists.txt
│   ├── Src/                 # Source files (main.c, uart_handler.c, app-fw-update.c, ...)
│   ├── Inc/                 # Headers
│   ├── Drivers/             # ST HAL & CMSIS (Apache-2.0)
│   └── STM32L476RGTX_FLASH.ld
├── common/
│   └── config/
│       ├── addresses/       # Memory layout definitions (conf-addr.h, conf-addr.sh, conf-addr.ld)
│       └── eval-config.h    # Measurement feature flags
├── scripts/                 # Build, flash, and clean scripts
├── server/                  # Python utilities for evaluation
│   ├── cycles-receiver.py   # Receives cycle measurements over UART
│   └── update-server.py     # Simulates a firmware update server
├── eval-data/               # Evaluation data (Clock-cycle-measurements.ods)
├── doc/                     # Architecture and memory map diagrams
├── st_nucleo_l4.cfg         # OpenOCD configuration for NUCLEO-L476RG
└── STM32L4x6.svd            # SVD file for debugging
```

## Building

The project builds two separate firmware binaries. Build scripts are provided in `scripts/`:

```sh
# Debug build (optimization -Og, debug symbols)
scripts/build-debug.sh

# MinSizeRel build (optimization -Os, used for evaluation measurements)
scripts/build-minsizerel.sh

# Release build (optimization -Ofast)
scripts/build-release.sh
```

Each script builds both `app.elf` and `active-rot.elf` using CMake and Ninja. Build output is placed in `active-rot/cmake-build-<type>-arm-none-eabi/` and `app/cmake-build-<type>-arm-none-eabi/`.

To clean build artifacts:

```sh
scripts/clean.sh
```

## Flashing

Flashing is done via OpenOCD using the on-board ST-Link debugger. The flash scripts build the firmware first, then program both binaries to their respective flash regions:

```sh
# Flash debug build
scripts/flash-debug.sh

# Flash MinSizeRel build (for evaluation)
scripts/flash-minsizerel.sh

# Flash release build
scripts/flash-release.sh
```

The ARoT binary is flashed to `0x08000000` and the App binary to `0x08040000`. Pre-verification is used to skip flashing if the binary is already present.

## Memory Layout

| Region | Start | End | Size | Description |
|--------|-------|-----|------|-------------|
| ARoT Flash | 0x08000000 | 0x08040000 | 256 KB | ARoT firmware code |
| App Flash | 0x08040000 | 0x08050000 | 64 KB | Application firmware code |
| ARoT Secure SRAM | 0x10000000 | 0x10008000 | 32 KB | ARoT privileged data (CCM RAM) |
| App SRAM | 0x20000000 | 0x20016000 | 88 KB | Application data |
| ARoT Code RAM | 0x20016000 | 0x20017000 | 4 KB | Transition code copied to RAM |
| Shared SRAM | 0x20017000 | 0x20018000 | 4 KB | Key transfer / shared data |

Memory addresses are defined in `common/config/addresses/conf-addr.h` (C header), `conf-addr.sh` (shell script for flash scripts), and `conf-addr.ld` (linker script).

## Evaluation and Measurements

### Cycle Count Measurements

Cycle counts are measured using the Data Watchpoint and Trace (DWT) cycle counter (`DWT->CYCCNT`) running at the MCU's 80 MHz clock. The cycle counter is enabled at startup in `active-rot/Src/main.c`.

Measurement flags are defined in `common/config/eval-config.h`. **Only one flag may be active at a time**; enabling multiple flags simultaneously invalidates measurements:

- `MEASURE_INTERRUPT_DELEGATION_CYCLES` — Interrupt delegation overhead
- `MEASURE_SERVICE_CALL_CYCLES` — Privileged service call overhead
- `MEASURE_UART_SCREENING_CYCLES` — UART message screening overhead (task spawn/despawn + message verification)
- `MEASURE_TICK_CYCLES` — Tick interrupt overhead
- `APP_BASELINE_WITHOUT_AROT` — Build the App baseline without ARoT (for code size comparison only; the baseline's firmware updater is non-functional as it overwrites its own flash memory)

To take measurements:

1. Edit `common/config/eval-config.h` to enable exactly one flag.
2. Build with MinSizeRel: `scripts/build-minsizerel.sh`
3. Flash: `scripts/flash-minsizerel.sh`
4. Capture results over UART: `python3 server/cycles-receiver.py` (listens on `/dev/ttyACM0` at 115200 baud)

### Code Size Measurements

After building, use `arm-none-eabi-size` on the generated `.elf` files:

```sh
arm-none-eabi-size active-rot/cmake-build-minsizerel-arm-none-eabi/active-rot.elf
arm-none-eabi-size app/cmake-build-minsizerel-arm-none-eabi/app.elf
```

## Technical Background

### Privilege Levels and Execution Modes

Normal execution is Thread Mode; handling of interrupts is Handler Mode. The processor starts in privileged Thread Mode. The `CONTROL.nPRIV` register bit controls privilege: 0 = privileged, 1 = unprivileged. The `CONTROL.SPSEL` register bit controls stack pointer selection in Thread Mode: 0 = MSP (Main Stack Pointer), 1 = PSP (Process Stack Pointer).

Code executed in unprivileged thread mode cannot change either `CONTROL.SPSEL` or `CONTROL.nPRIV`. When entering an interrupt, the processor switches to Handler Mode, which is always privileged and always uses MSP regardless of `CONTROL` settings. Upon return (`BX LR` with an `EXC_RETURN` value), the processor restores the previous mode per `CONTROL`.

### Interrupt Handling

On exception entry, the hardware stacks registers `R0-R3, R12, LR, PC, xPSR` (32 bytes) onto the active stack (MSP or PSP). The `LR` register is loaded with an `EXC_RETURN` value:

- `0xFFFFFFF1`: Return to Handler Mode, use MSP
- `0xFFFFFFF9`: Return to Thread Mode, use MSP
- `0xFFFFFFFD`: Return to Thread Mode, use PSP

Interrupts can be nested and tail-chained. Interrupt handlers always execute in Handler Mode (privileged, MSP).

### Architecture

The ARoT and the App are two separate binaries. The MPU protects critical peripherals and memory of the ARoT. The ARoT may be bootstrapped by another Root of Trust. Any interrupt triggers the ARoT's interrupt handler, which may be used to recover the device.

When jumping from ARoT to App, the ARoT loads a few lines of assembler code into a privileged RW / unprivileged RO RAM region, then executes those lines. These lines switch the processor to unprivileged mode and jump to the App.

#### Normal App Execution

The App runs in unprivileged Thread Mode using the PSP.

#### Interrupt Execution

When an interrupt fires, the hardware loads registers onto the stack and sets `LR` to an `EXC_RETURN` value. Usually this is unprivileged Thread Mode. When the code jumps into the ARoT interrupt handler, it switches to Handler Mode. In this mode, MSP is used, so the stack automatically switches to privileged memory.

##### Normal Interrupt Execution

The interrupt is handled by the ARoT handler using privileged memory (MSP).

##### Full ARoT Execution

If a critical trigger is met (e.g., a trigger keyword received via UART), the App may need to be fully interrupted. The interrupt handler manipulates the stack and registers so that `BX LR` returns into privileged execution in the ARoT, using a fresh stack in privileged memory. This can be used to update the application. After finishing, the ARoT may reboot, return to the interrupted instruction using the unprivileged stack, or call the App using a fresh unprivileged stack.

##### Interrupt Forwarding to App

Interrupts can be forwarded to the App, but App IRQ handlers must not execute in Handler Mode (which is privileged). Instead, App IRQ handlers run in unprivileged Thread Mode.

The forwarding IRQ handler saves the interrupted context in privileged memory and prepares a new App IRQ Stack. It puts a synthetic stack frame on the App IRQ Stack and switches PSP to it. When the forwarding handler exits via `BX LR`, the hardware jumps into the App IRQ Handler in unprivileged Thread Mode.

After the App IRQ Handler finishes, it issues an SVC. The SVC Handler (running in privileged Handler Mode) restores the originally interrupted context and switches to the original App stack. When the SVC Handler exits, the interrupted context resumes.

To prevent lower-priority interrupts from preempting the App IRQ Handler, `BASEPRI` is set to the priority of the currently handled interrupt. Higher-priority interrupts can still preempt, so multiple interrupted contexts must be saveable for correct nesting.

A malicious App IRQ Handler may block and manipulate the stack to prevent the SVC. In this state, lower-priority interrupts will not fire. To enable recovery, a high-priority tick interrupt checks for blocking App IRQ behavior (counting ticks since the last forwarded IRQ without a subsequent SVC). If detected, the App is interrupted and recovery is initiated.

#### Transition Mechanism

When the ARoT transitions to the App, it copies a small code stub into a RAM region that is privileged-writable but unprivileged-read-only. This stub switches the processor to unprivileged mode and jumps to the App entry point. The transition handler in `active-rot/Src/transition_handler.c` implements this mechanism.

### FAQ

1. **Can unprivileged code manipulate `LR` to affect the return type after interrupt handling?**
   No. `LR` is set by hardware before jumping to the interrupt handler. The App may manipulate `LR`, but it will be overwritten by hardware before the jump, so manipulation only affects App execution.

2. **Can the App jump into ARoT code without issuing an interrupt?**
   No. In unprivileged Thread Mode, privileged memory cannot be read, written, or executed. The App would need to raise privileges (impossible) or issue an interrupt (which transfers control to the ARoT).

3. **Can the App manipulate peripherals to suppress interrupts?**
   If peripheral configuration is protected by the MPU, the App cannot manipulate them. Critical peripheral configuration should be protected by the MPU.

4. **Can the App manipulate interrupt execution and system behavior?**
   The SCB and NVIC registers can only be accessed in privileged execution modes. These control interrupt and system behavior, so manipulation is not possible from unprivileged code.

## Known Limitations

- The baseline firmware updater (`APP_BASELINE_WITHOUT_AROT`) is non-functional: it overwrites its own code during firmware updates. It exists only for code size comparison.
- UART handling has been improved after the paper evaluation. The paper-evaluation branch reflects the exact state used for paper measurements.
- Only the guaranteed execution aspect and demonstration code for firmware updates is implemented. Secure/Measured Boot, proper security for firmware updates, and runtime attack detection (as discussed in the paper) are not included.

## Branch and Tag Structure

- **`paper-evaluation` tag**: The exact state of the code used to produce the measurements in the paper. All paper numbers (Tables 2-4) were generated from this commit.
- **`main` branch**: Contains UART stability improvements and code size optimizations (in regards to printf / UART debug output).

## License

This project is licensed under the MIT License. See [LICENSE](LICENSE) for details.

### Third-Party Software

- **ST HAL and CMSIS** (`active-rot/Drivers/`, `app/Drivers/`): Licensed under the Apache License 2.0. See `Drivers/CMSIS/LICENSE.txt` and `Drivers/STM32L4xx_HAL_Driver/LICENSE.txt`.
- **WjCryptLib SHA-256 / HMAC-SHA-256** (`active-rot/Src/sha256.c`, `active-rot/Src/hmac_sha256.c`): Public domain, by Tom St Denis and WaterJuice.
