---
title: Calculator (ck-calc)
sidebar_label: Calculator
description: Desktop calculator with Basic immediate-execution and Scientific formula modes, keyboard input, clipboard integration, and CDE session persistence.
---

# Calculator (`ck-calc`)

`ck-calc` (`CkCalc` X application class) is a native Motif/CDE desktop calculator providing both a classic **Basic** immediate-execution keypad and a **Scientific** expression-evaluation layout, styled automatically from the active CDE color palette.

![Calculator in Basic mode with CDE palette-styled operator buttons](../images/ck-calc-1.png)

## Modes and layout

Switch modes from **View → Basic** or **View → Scientific**:

| Mode | Grid | Evaluation model | Window width |
| --- | --- | --- | --- |
| **Basic** | 4 × 5 | Immediate arithmetic (`+`, `-`, `*`, `/`, `%`, `+/-`) | `280 px` |
| **Scientific** | 10 × 5 | Parenthesized formula evaluator with memory, powers, roots, logarithms, factorials, constants, and trigonometry | `640 px` |

- **Palette integration:** Operator buttons (`/`, `*`, `-`, `+`, `=`) and top utility keys (`<`, `AC`, `%`) read the active CDE `ColorObj` color sets (`src/shared/cde_palette.c`) so keypad contrast tracks the current CDE Style Manager palette.
- **Thousands separators:** Toggle **View → Show thousands separators** to group integer digits according to the active locale.
- **Display:** A sunken field with two lines. The lower line is the value or the formula being typed. The upper line shows what led to it: the first operand and the pending operator in Basic mode (`200 *`), or the evaluated formula in Scientific mode (`2+3 =`). An `M` at its left edge means a value is stored in memory.
- **Key faces:** Keys carry mathematical notation rather than typed-out names: `×`, `÷`, `−`, `±`, a raised exponent (x², xʸ, eˣ, 10ˣ), a radical with its bar (√x, ³√x, ʸ√x), a lowered base (log₁₀), `π`, and `sin⁻¹` for the inverse functions. The faces are composed from the desktop's own interface font, the next smaller size of it, and the Adobe Symbol font, all bitmap fonts of the `xfonts-100dpi` kind that CDE already uses; the radical is drawn. Where one of these fonts is missing, the keys show plain text names instead (`sqrt`, `x^2`, `*`). The function keys are set one size smaller than the number pad. The display and the formula line always use plain text (`sqrt(9)/3`).
- **Angle units (Scientific mode):** The angle key in the bottom row is labeled with the active unit (`Rad`, `Deg`, `Grad`, or `Turn`) and steps to the next one.
- **`2nd` functions (Scientific mode):** Press the `2nd` key to switch the trigonometric keys to their inverses (`asin`, `acos`, `atan`, `asinh`, `acosh`, `atanh`), `10^x` to `2^x` and `log10` to `log2`. All other keys keep their function. `2nd` stays down, shown as a pressed key, until one of these keys has been used or it is pressed again.

## Formulas (Scientific mode)

The display shows the formula as it is typed; `=` evaluates it.

| Rule | Example |
| --- | --- |
| `*` and `/` before `+` and `-`; powers before the sign; powers group from the right | `-2^2` is `-4`, `2^3^2` is `512` |
| A value directly before a parenthesis, constant or function is multiplied | `2pi`, `3(4+1)`, `2sqrt(16)` |
| `!` and `%` follow the value they apply to; `%` means "divided by 100" | `2+3!` is `8`, `200*10%` is `20` |
| `pi` and `e` are entered by name and keep their full precision | `sin(pi)` is `0` |
| `EE` writes the exponent marker `E` of a number | `1.5E3` is `1500` |
| `1/x` takes the reciprocal of everything entered so far | `2+3` becomes `1/(2+3)` |
| `+/-` negates everything entered so far, and back | `2+3` becomes `-(2+3)` |
| `x^1/y` starts a root as a power | `8^(1/3)` |
| Trigonometric functions use the selected angle unit; hyperbolic functions never do | `sinh(1)` is the same in `Deg` and `Rad` |

After a result, an operator key continues from that result, while a digit, constant or function starts a new formula. `mr` inserts the stored value at the end of the formula. Factorials are defined for whole numbers from 0 to 170. An incomplete or undefined formula shows `Error`.

## Menus and clipboard

| Menu / Control | Action | Shortcut |
| --- | --- | --- |
| **File → New** | Spawn an independent `ck-calc` window | `Ctrl+N` |
| **File → Close** | Save view/session state and close the window | `Alt+F4` |
| **Edit → Copy** | Copy the value shown (of a formula: its result) | `Ctrl+C` |
| **Edit → Paste** | Paste a number from the clipboard | `Ctrl+V` |
| **View → Show thousands separators** | Toggle grouped digit formatting | — |
| **View → Basic / Scientific** | Switch keypad layout and evaluation mode | — |
| **Help → About** | Open the tabbed About dialog | — |
| **Display right-click (`Button3`)** | Open popup menu with the same **Copy** and **Paste** (both flash `COPIED` / `PASTED` briefly) | — |

## Keyboard input

`ck-calc` routes keyboard events through an internal focus proxy so numeric entry works regardless of which button last had focus:

- **Digits:** `0`–`9` and numeric keypad `KP_0`–`KP_9` (including un-NumLocked keypad navigation keys).
- **Operators:** `+`, `-`, `*`, `/`, `%` (and keypad equivalents).
- **Decimal separator:** Locale decimal character (`.` or `,`) and `KP_Decimal`.
- **Evaluate:** `=`, `Return`, or `KP_Enter`.
- **Backspace:** `BackSpace`, `Delete`, or `KP_Delete` (the `←` key).
- **All Clear (`AC`):** `A`, `C` (case-insensitive) or `Escape`.
- **Scientific mode:** `(`, `)`, `^` (power) and `!` (factorial).

> [!NOTE]
> `C` alone triggers **AC** (All Clear) for classic desk-calculator typing; `Ctrl+C` copies.

## Command-line options and persistence

```sh
ck-calc [-session <session_id>] [Xt options...]
```

- **User preferences:** Stored in `$XDG_CONFIG_HOME/ck-core/ck-calc.view` (default `~/.config/ck-core/ck-calc.view`), recording `show_thousands`, `mode`, and `trig_mode`.
- **CDE session state:** Responds to `WM_SAVE_YOURSELF` via `DtSessionSavePath` / `DtSessionRestorePath` (`src/shared/session_utils.c`), saving window position (`x`, `y`, `w`, `h`), the current `display` value, `show_thousands`, `mode`, and `trig_mode`.

## Current limitations

- Function names cannot be typed on the keyboard; use the keypad for them.
- In **Basic** mode `%` after `+` or `-` takes the percentage of the first operand (`200 + 10 %` adds 20); in a **Scientific** formula `%` always means "divided by 100".
- Window dimensions are fixed to each mode's keypad metrics (maximize and manual resize decorations are disabled).
