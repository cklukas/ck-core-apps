---
title: Calculator (ck-calc)
sidebar_label: Calculator
description: Desktop calculator with Basic immediate-execution and Scientific formula modes, keyboard input, clipboard integration, and CDE session persistence.
---

# Calculator (`ck-calc`)

`ck-calc` (`CkCalc` X application class) is a native Motif/CDE desktop calculator providing both a classic **Basic** immediate-execution keypad and a **Scientific** expression-evaluation layout, styled automatically from the active CDE color palette.

![Calculator in Basic mode with CDE palette-styled operator buttons](../images/ck-calc-1.png)

## Modes and layout

Switch modes from **View → Basic**, **View → Scientific** or **View → Programmer**:

| Mode | Keys | How it calculates |
| --- | --- | --- |
| **Basic** | 4 × 6 | Immediate arithmetic (`+`, `-`, `*`, `/`, `%`, `+/-`) with memory keys: each operator is applied as the next one is pressed |
| **Scientific** | 10 × 5 | A formula with parentheses, memory, powers, roots, logarithms, factorials, constants and trigonometry, evaluated by `=` |
| **Programmer** | 10 × 5 | A formula of whole numbers of a chosen word size, in base 16, 10, 8 or 2, with logic operations, shifts and rotates |

The window uses a standard Motif `XmMainWindow` (`menubar` above a flat `XmForm` work area inside `dtwm`'s recessed client frame), takes the size its keys and single-row menu bar need across Classic and Modern Xft typography, and can be made larger so the keypad grows with it.

- **Palette integration:** Operator buttons (`/`, `*`, `-`, `+`, `=`), top utility keys (`<`, `AC`, `%`), and digit keys track the active CDE `ColorObj` palette (`src/shared/cde_palette.c`, including `primary`, `active`, and `inactive` slot updates) and CK Core Motif appearance profile (`classic`, `modern_light`, `modern_dark`, `high_contrast`) live via `RESOURCE_MANAGER` and `SDT Pixel Set` updates without restarting `ck-calc`, restoring crisp 2 px raised 3D bevels in Classic CDE mode and 1 px elevated cards in Modern profiles.
- **Thousands separators:** Toggle **View → Show thousands separators** to group integer digits according to the active locale.
- **Display:** A sunken field with two lines. The lower line is the value or the formula being typed. The upper line shows what led to it: the first operand and the pending operator in Basic mode (`200 *`), or the evaluated formula in Scientific mode (`2+3 =`). An `M` at its left edge means a value is stored in memory. Both lines are drawn in mathematical notation, like the faces of the keys: `2*pi^2-sqrt(2)` appears as 2×π²−√(2), with exponents raised, using crisp anti-aliased Xft/Cairo typography in modern profiles and classic CDE interface fonts in Classic mode. A formula longer than the line scrolls so that the caret stays in view.
- **Key faces:** Keys carry mathematical notation rather than typed-out names: `×`, `÷`, `−`, `±`, a raised exponent (x², xʸ, eˣ, 10ˣ), a radical with its bar (√x, ³√x, ʸ√x), a lowered base (log₁₀), `π`, and `sin⁻¹` for the inverse functions. In Classic CDE mode, the faces are composed from the desktop's interface bitmap fonts and Adobe Symbol font; in Modern Motif and High Contrast profiles (and across HiDPI scales), key faces are rendered with anti-aliased Cairo/Pango typography directly onto each key's harmonized surface color. Where classic bitmap fonts are missing, plain text names are shown (`sqrt`, `x^2`, `*`). The function keys are set one size smaller than the number pad.
- **Angle units (Scientific mode):** The angle key in the bottom row is labeled with the active unit (`Rad`, `Deg`, `Grad`, or `Turn`) and steps to the next one.
- **`2nd` functions (Scientific mode):** Press the `2nd` key to switch the trigonometric keys to their inverses (`asin`, `acos`, `atan`, `asinh`, `acosh`, `atanh`), `10^x` to `2^x` and `log10` to `log2`. All other keys keep their function. `2nd` stays down, shown as a pressed key, until one of these keys has been used or it is pressed again.

## Numbers and their display

Every value is held with about 31 significant digits, more than the display ever shows, so that all the digits shown are correct and decimal arithmetic comes out as typed: `0.1 + 0.2` is `0.3`, `1/3*3` is `1`, and `0.1 + 0.7 - 0.8` is `0`. A result stays behind the display at its full precision: the next operation works on the value, not on the rounded digits.

**View → Notation** and **View → Digits** set how results are written:

| Notation | The digit count is | `1234.5678` with 4 digits |
| --- | --- | --- |
| **General** | the significant digits; trailing zeros are dropped and an exponent appears only when needed | `1235` |
| **Fixed** | the digits after the decimal point | `1234.5678` |
| **Scientific** | the digits after the decimal point of the mantissa | `1.2346E+3` |
| **Engineering** | the same, with an exponent that is a multiple of three | `1.2346E+3` |

Up to 25 digits can be shown. Digits are rounded half away from zero. The full precision holds for magnitudes between about `1E-290` and `1E+290`.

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

After a result, an operator key continues from that result, which the formula then shows as `ans` and uses at its full precision; a digit, constant or function starts a new formula. `mr` inserts the stored value at the end of the formula. Factorials are defined for whole numbers from 0 to 170. An incomplete or undefined formula shows `Error`.

**Editing.** A caret shows where typing goes. `Left` and `Right` move it, `Home` and `End` jump to the ends, a click into the formula places it, `BackSpace` deletes before it and `Delete` after it. A function with its parenthesis (`sin(`), `ans` and `pi` are moved over and deleted as one piece.

**Typing names.** Functions, constants and stored values can be typed: `sin(pi/6)`, `sqrt(2)`, `ln(10)`, `2g`. The functions are `sqrt`, `cbrt`, `exp`, `ln`, `log` or `log10`, `log2`, `sin`, `cos`, `tan`, `asin`, `acos`, `atan`, `sinh`, `cosh`, `tanh`, `asinh`, `acosh` and `atanh`. A capital `E` is the exponent marker of a number.

## Programmer mode

Numbers are words of 8, 16, 32 or 64 bits, read as signed (two's complement) or unsigned. Every result wraps to the word size, as it would in a machine register.

- **Bases:** The `HEX`, `DEC`, `OCT` and `BIN` keys choose the base in which numbers are typed and shown; the active one looks held down, and digit keys that do not exist in the base are disabled. Below the display the current value is shown in base 16, 10 and 8 at the same time.
- **Bit field:** The value's bits are shown in two rows of 32, numbered from 63 down to 0. Clicking a bit flips it. Bits beyond the word size are only hinted.
- **Word size and sign:** The word-size key steps through 8, 16, 32 and 64 bits; the key beside it switches between signed (`Signed`) and unsigned (`Unsgnd`). A value on the display is carried over; a signed value keeps its sign when the word grows.
- **Operators**, loosest binding first: `OR` `NOR`, `XOR` `XNOR`, `AND` `NAND`, `<<` `>>` `ROL` `ROR`, `+` `-`, `*` `/` `MOD`, then `NOT` and the sign. `>>` keeps the sign of a signed word; `/` and `MOD` follow the signedness. `ROL` and `ROR` rotate within the word.
- **Editing:** The formula has a caret like the Scientific one: `Left`, `Right`, `Home`, `End` or a click move it, `BackSpace` and `Delete` remove what is before or after it. An operator with its blanks (` AND `), `NOT ` and `ans` are moved over and deleted as one piece. A digit can only be typed where the number it joins still fits the word.
- **Other keys:** `00` types two zeros; `+/-` negates the value (two's complement); `ans` stands for the previous result.

## Memory and constants

- **Memory:** `m+` and `m-` add the value on the display to the memory or subtract it, `mr` recalls it and `mc` clears it. The keys are in every mode; in Basic mode they form a row of their own, and pressing one ends the number being typed. An `M` on the display shows that the memory holds a value.
- **Constants:** **Constants → Store Value As...** stores the value on the display under a name of lower-case letters and digits, such as `g` or `r2`. The menu lists the stored values; choosing one writes its name into the formula (Scientific mode) or puts its value on the display (Basic and Programmer mode). In a formula a stored name is a value like `pi`, used at its full precision. **Constants → Remove** deletes one. Up to 24 constants are kept, across sessions, in `ck-calc.constants` beside the preferences file.

## History

**View → Show History** (`Ctrl+H`) opens a tape beside the keypad that lists every calculation completed in this session, in all modes, as `formula = result`. Clicking a line puts its result back on the display, at full precision: into the formula being typed, or as a value on its own. **Edit → Copy History** puts the whole tape on the clipboard as text, one calculation per line; **Edit → Clear History** empties it. The tape holds the last 200 calculations and is not saved when the window closes.

## Menus and clipboard

| Menu / Control | Action | Shortcut |
| --- | --- | --- |
| **File → New** | Spawn an independent `ck-calc` window | `Ctrl+N` |
| **File → Close** | Save view/session state and close the window | `Alt+F4` |
| **Edit → Copy** | Copy the value shown (of a formula: its result) | `Ctrl+C` |
| **Edit → Paste** | Paste a number from the clipboard | `Ctrl+V` |
| **View → Show thousands separators** | Toggle grouped digit formatting | — |
| **Edit → Copy History** | Copy the history tape as text | — |
| **Edit → Clear History** | Empty the history tape | — |
| **View → Notation** | General, Fixed, Scientific or Engineering | — |
| **View → Digits** | The digit count of the notation, 0 to 25 | — |
| **View → Basic / Scientific / Programmer** | Switch keypad layout and evaluation mode | — |
| **View → Show History** | Open or close the history tape | `Ctrl+H` |
| **Constants** | Stored values: insert one, store the displayed value under a name, remove one | — |
| **Help → About** | Open the tabbed About dialog | — |
| **Display right-click (`Button3`)** | Open popup menu with the same **Copy** and **Paste** (both flash `COPIED` / `PASTED` briefly) | — |

## Keyboard input

`ck-calc` routes keyboard events through an internal focus proxy so numeric entry works regardless of which button last had focus:

- **Digits:** `0`–`9` and numeric keypad `KP_0`–`KP_9` (including un-NumLocked keypad navigation keys).
- **Operators:** `+`, `-`, `*`, `/`, `%` (and keypad equivalents).
- **Decimal separator:** Locale decimal character (`.` or `,`) and `KP_Decimal`.
- **Evaluate:** `=`, `Return`, or `KP_Enter`.
- **Backspace:** `BackSpace`, `Delete`, or `KP_Delete` (the `←` key).
- **All Clear (`AC`):** `Escape` in every mode; in Basic mode also `A` and `C` (case-insensitive).
- **Scientific mode:** `(`, `)`, `^` (power), `!` (factorial), letters for names, `Left`, `Right`, `Home`, `End` and `Delete` for editing.
- **Programmer mode:** `A`–`F` are digits; `&` (AND), `|` (OR), `^` (XOR), `~` (NOT), `<` (shift left), `>` (shift right), `%` (MOD), `(`, `)`, and `Left`, `Right`, `Home`, `End`, `Delete` for editing. All Clear is `Escape` here, since `A` and `C` are digits.

> [!NOTE]
> In Basic mode `C` alone triggers **AC** (All Clear) for classic desk-calculator typing; `Ctrl+C` copies in every mode.

## Command-line options and persistence

```sh
ck-calc [-session <session_id>] [Xt options...]
```

- **User preferences:** Stored in `$XDG_CONFIG_HOME/ck-core/ck-calc.view` (default `~/.config/ck-core/ck-calc.view`), recording `show_thousands`, `mode`, `trig_mode`, `notation`, `digits`, the Programmer settings `word_bits`, `base` and `signed`, and `show_history`.
- **CDE session state:** Responds to `WM_SAVE_YOURSELF` via `DtSessionSavePath` / `DtSessionRestorePath` (`src/shared/session_utils.c`), saving window position (`x`, `y`, `w`, `h`), the current `display` value, `show_thousands`, `mode`, and `trig_mode`.

## Current limitations

- In **Basic** mode `%` after `+` or `-` takes the percentage of the first operand (`200 + 10 %` adds 20); in a **Scientific** formula `%` always means "divided by 100".
- The Programmer mode has no memory of fractional values: a stored value is recalled only if it is a whole number that fits the word.
- The key labels keep their font size when the window is enlarged.
