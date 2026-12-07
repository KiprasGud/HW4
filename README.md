# HW4 – Two-Player Reaction Game

Arduino Uno reaction game for two players. After a random delay an LED lights up; the player who presses their button first wins the round. Pressing too early gives the point to the opponent. The game is played until one player reaches the configured number of wins.

- **I2C:** 16x2 LCD (PCF8574 / HW-61 backpack) shows the game
- **UART:** text command interface over Serial (9600 baud)
- **EEPROM:** player names, win target and a TOP 3 table of fastest reactions
- **Interrupts:** INT0/INT1 capture button presses with `micros()` precision, Timer1 drives a 10 ms system tick
- No `delay()`: all logic runs in a main-loop state machine

---

## Build Steps

`platformio.ini`:

```ini
[env:uno]
platform = atmelavr
board = uno
framework = arduino
monitor_speed = 9600
monitor_echo = yes
monitor_eol = LF
lib_deps =
    marcoschwartz/LiquidCrystal_I2C@^1.1.4
```

1. Open the project with PlatformIO (code in `src/main.cpp`).
2. If the LCD stays blank, change the address in `main.cpp` from `0x27` to `0x3F`.
3. Build: `pio run`
4. Upload: `pio run -t upload` (close the Serial Monitor first)
5. Serial Monitor: `pio device monitor`, type commands and press Enter.

---

## Wiring / Schematic

| Arduino pin | Connected to | Function |
|---|---|---|
| A4 (SDA) | LCD backpack SDA | I2C data |
| A5 (SCL) | LCD backpack SCL | I2C clock |
| D2 (INT0) | Button → GND | Player 1 (internal pull-up) |
| D3 (INT1) | Button → GND | Player 2 (internal pull-up) |
| D4 | Piezo → GND | Start / win / false-start sounds |
| D8 | 330 Ω → LED → GND | "GO" signal |
| 5V / GND | LCD VCC / GND | Power |

```
 5V ── LCD VCC          A4 ── LCD SDA
 GND ─ LCD GND          A5 ── LCD SCL

 D2 ──[P1 button]── GND
 D3 ──[P2 button]── GND
 D4 ──[piezo]────── GND
 D8 ── 330 Ω ──[LED >|]── GND
```

LED current ≈ (5 V − 2 V) / 330 Ω ≈ 9 mA.

---

## Game Flow (State Machine)

```
 BOOT ─(1.5 s)─► IDLE ─(any button)─► WAIT ─(random 1.5–4 s)─► GO
                  ▲                    │                        │
                  │            press too early           first press / 2 s timeout
                  │                    ▼                        ▼
             GAME_OVER ◄─(win target)─ ROUND_END ◄──────────────┘
              (5 s)                    (2.5 s, otherwise next round → WAIT)
```

| State | What happens |
|---|---|
| `BOOT` | Title and EEPROM status (`EEPROM OK` / `EEPROM default`) |
| `IDLE` | Shows win target; any button starts a game |
| `WAIT` | LED off, random delay; a press here is a false start |
| `GO` | LED on + beep; first press wins, reaction time in ms |
| `ROUND_END` | Round result, new record message, score |
| `GAME_OVER` | Match winner and final score |

---

## UART Commands

Type in the Serial Monitor and press Enter (upper or lower case).

| Command | Example | Response |
|---|---|---|
| `HELP` | `HELP` | List of commands and current settings |
| `NAME 1 <name>` | `NAME 1 Kipras` | `OK: P1 = Kipras` (max 7 characters) |
| `NAME 2 <name>` | `NAME 2 Tomas` | `OK: P2 = Tomas` |
| `WINS <1..9>` | `WINS 5` | `OK: iki 5 pergaliu` |
| `TOP` | `TOP` | TOP 3 fastest reactions |
| `SCORE` | `SCORE` | Current score |
| `CLEAR` | `CLEAR` | Deletes the TOP 3 table |

Invalid input returns an error message with a usage example. The game also logs every round result to Serial.

---

## Timer Configuration

Timer1, CTC mode, 10 ms system tick:

```
16 MHz / 64 = 250 000 Hz
OCR1A = 250 000 / 100 − 1 = 2499  →  10 ms
```

| Register | Value | Meaning |
|---|---|---|
| `TCCR1A` | `0` | Normal port operation |
| `TCCR1B` | `WGM12` | CTC mode |
| `TCCR1B` | `CS11 \| CS10` | Prescaler 64 |
| `OCR1A` | `2499` | Compare value (10 ms) |
| `TIMSK1` | `OCIE1A` | Compare A interrupt enabled |

The tick drives all timeouts (boot screen, random wait, 2 s reaction limit, result screens). Reaction time itself is measured with `micros()` in the button ISRs, so it is not limited by the 10 ms tick.

| Timer | Used by |
|---|---|
| Timer0 | `millis()`, `micros()` |
| Timer1 | 10 ms system tick |
| Timer2 | `tone()` for the piezo |

---

## ISR Roles

ISRs are in section **3. PERTRAUKIMAI** of `main.cpp`. They only record events; all logic runs in `loop()`.

| ISR | Source | Role |
|---|---|---|
| `TIMER1_COMPA_vect` | Timer1 compare A, every 10 ms | `tickFlag = true` |
| `player1ISR()` | INT0 (D2), falling edge | Stores `micros()` of the **first** press of player 1 |
| `player2ISR()` | INT1 (D3), falling edge | Stores `micros()` of the **first** press of player 2 |

Button interrupts are attached with `attachInterrupt(digitalPinToInterrupt(pin), isr, FALLING)`.

- **Debouncing:** only the first press per round is stored, so contact bounce cannot change the result. Presses during the first 0.3 s of a round are ignored to filter bounce from the previous press.
- **Simultaneous presses:** both timestamps are compared with `(long)(t1 - t2)`, which is correct even when `micros()` overflows.
- **Shared data:** ISR variables are `volatile`; the main loop copies them with interrupts briefly disabled (`noInterrupts()` / `interrupts()`).

---

## EEPROM Layout

One struct (`SavedData`, 50 bytes) stored from address 0:

| Address | Size | Field | Default |
|---|---|---|---|
| 0 | 1 B | `magic` | `0xC4` |
| 1 | 1 B | `version` | `1` |
| 2 | 1 B | `winsNeeded` | `3` (1–9) |
| 3–10 | 8 B | `names[0]` | `"P1"` |
| 11–18 | 8 B | `names[1]` | `"P2"` |
| 19–28 | 10 B | `top[0]` (name 8 B + ms 2 B) | `"---"`, `9999` |
| 29–38 | 10 B | `top[1]` | `"---"`, `9999` |
| 39–48 | 10 B | `top[2]` | `"---"`, `9999` |
| 49 | 1 B | `checksum` | XOR of bytes 0–48 |

- **Validation:** on boot, magic, version, checksum and `winsNeeded` range are checked; on failure defaults are written and the LCD shows `EEPROM default`.
- **Write-on-change:** EEPROM is written only when a name or win target is changed by command, when a new TOP 3 record is set, or on `CLEAR`. `EEPROM.put()` additionally rewrites only bytes that differ.
