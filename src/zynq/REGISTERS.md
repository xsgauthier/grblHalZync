# Technical Note: Motion Controller & I/O Register Map (`/dev/axis_fifo0`, `/dev/uio0`, `/dev/uio1`)

This technical note specifies the 32-bit AXI-Stream FIFO command words written to `/dev/axis_fifo0` and the control/status registers exposed via `/dev/uio0` and `/dev/uio1`.

---

## 1. `/dev/axis_fifo0` — 32-Bit Command Word Formats

`/dev/axis_fifo0` accepts 32-bit words routed through an embedded AXI-Stream router using the top 2 bits (`[31:30]`). Bit layout depends on the selected router port and sideband fields.

### 1.1 Stepper Command Word (`ROUTER_STEPPER_PORT = 0`)

Calculated bit positions from macros (`ROUTER_BITS = 2`, `NUM_AXES = 3`):
* **Router field:** `32 - 2 = 30` -> bits `[31:30]` (2 bits)
* **Delay field:** `32 - 2 - (2 * 3) = 24` -> bits `[23:0]` (24 bits)
* **Enable / Step mask (`step_mask`):** `ENABLE_POS = 24` -> bits `[26:24]` (3 bits)
* **Direction mask (`dir_mask`):** `DIRECTION_POS = 24 + 3 = 27` -> bits `[29:27]` (3 bits)

```text
 31  30 | 29  28  27 | 26  25  24 | 23                                      0
+-------+------------+------------+-----------------------------------------+
| Route |  Dir Mask  |  Step Mask |               Delay (Prescaled)         |
| (00)  |  Z   Y   X |  Z   Y   X |                 24 bits                 |
+-------+------------+------------+-----------------------------------------+
  2 bits    3 bits       3 bits                        24 bits
```

* **Router (`[31:30]`):** Set to `0` (`2'b00`, `ROUTER_STEPPER_PORT`) to route the command to the stepper engine.
* **Direction Mask (`[29:27]`):** 3-bit direction flags for axes X (bit 27), Y (bit 28), and Z (bit 29) (`NUM_AXES_MASK = 0x7`).
* **Step Mask (`[26:24]`):** 3-bit step/enable flags for axes X (bit 24), Y (bit 25), and Z (bit 26) (`NUM_AXES_MASK = 0x7`).
* **Delay (`[23:0]`):** 24-bit delay value (`DELAY_MASK = 0x00FFFFFF`). Enqueued after scaling by `DELAY_SCALING`, clamping to at least `MIN_DELAY_CYCLES` (`4200`), dividing by `STEP_PRESCALER` (`125`), and clipping to `MAX_DELAY_CYCLES` (`0x00FFFFFF`).

---

### 1.2 I/O Expander Command Word (`ROUTER_OUTPUTS_PORT = 1`)

Calculated bit positions from macros (`IOEXPANDER_IO_BITS = 16`, `IOEXPANDER_ADDR_BITS = 3`, `ROUTER_POS = 30`):
* **Swapped I/O value:** `IOEXPANDER_IO_POS = 0` -> bits `[15:0]` (16 bits)
* **PCF expander address:** `IOEXPANDER_ADDR_POS = 16` -> bits `[18:16]` (3 bits)
* **Spindle PWM (sideband note):** bits `[26:19]` (8 bits, 0–255)
* **Router field:** `ROUTER_POS = 30` -> bits `[31:30]` (2 bits)

```text
 31  30 | 29  28  27 | 26              19 | 18  17  16 | 15              0
+-------+------------+--------------------+------------+-----------------+
| Route |  Unused?   |    Spindle PWM     |  PCF Addr  |  Swapped I/O    |
| (01)  |  (000)     |     (8 bits)       |  (3 bits)  |   (16 bits)     |
+-------+------------+--------------------+------------+-----------------+
  2 bits    3 bits           8 bits            3 bits          16 bits
```

* **Router (`[31:30]`):** Set to `1` (`2'b01`, `ROUTER_OUTPUTS_PORT`) to route the word to the outputs/I/O expander path.
* **Unused / Reserved (`[29:27]`):** Cleared to `0` in `axis_ioexpander_outputs_enqueue()`.
* **Spindle PWM (`[26:19]`):** 8-bit spindle PWM duty/value field occupying bits 19 through 26.
* **PCF Address (`[18:16]`):** 3-bit address selector (`pcf_address & 0x7`) targeting the I/O expander (`[0100AAA0][P0X][P1X]` format on the bus).
* **Swapped I/O (`[15:0]`):** 16-bit output payload with high and low bytes swapped (`((value & 0x00FFU) << 8U) | ((value & 0xFF00U) >> 8U)`) prior to shifting into bits `[15:0]`.

---

## 2. `/dev/uio0` — Homing Configuration Register (Write-Only)

Controls homing execution via a write-only UIO register.

```text
 31                                            2 |   1   |   0   |
+------------------------------------------------+-------+-------+
|                    Unused                      | Abort | Start |
|                                                | Home  | Home  |
+------------------------------------------------+-------+-------+
                     30 bits                        1 bit   1 bit
```

* **Bit 0 — Start Homing:** Write `1` to initiate the homing sequence.
* **Bit 1 — Abort Homing:** Write `1` to abort an active homing sequence.
* **Bits `[31:2]` — Unused:** Reserved / unimplemented.

---

## 3. `/dev/uio1` — Homing & Limit Status Register (Read-Only)

Reports limit switch states and homing state machine status via a read-only UIO register.

```text
 31                                    6 |   5   |   4   |   3   | 2   1   0 |
+----------------------------------------+-------+-------+-------+-----------+
|                 Unused                 | Home  | Homed | Home  | Limit Sw  |
|                                        | Fault |       | Actv  | Z   Y   X |
+----------------------------------------+-------+-------+-------+-----------+
                 26 bits                   1 bit   1 bit   1 bit     3 bits
```

* **Bits `[2:0]` — Limit Switch X, Y, Z:** Limit switch states for axes X (bit 0), Y (bit 1), and Z (bit 2).
* **Bit 3 — Homing Active:** High (`1`) while a homing cycle is in progress.
* **Bit 4 — Homed:** High (`1`) when homing has completed successfully.
* **Bit 5 — Home Fault:** High (`1`) when a homing fault condition occurs.
* **Bits `[31:6]` — Unused:** Reserved / unimplemented.

---

## 4. Implementation & Integration Notes

* **Write-only / read-only UIO semantics:** Do not read back `/dev/uio0` or write to `/dev/uio1` expecting register state changes; treat `/dev/uio0` strictly as a command/strobe write target and `/dev/uio1` strictly as a status read source.