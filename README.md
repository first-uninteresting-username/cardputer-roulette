# Cardputer Roulette

European single-zero roulette for 1-8 people passing around one M5Stack Cardputer or Cardputer ADV.

![Simulated screens](screens.png)

## Flash

- **USB:** hold G0 while plugging in the cable, then
  `esptool --chip esp32s3 write_flash 0x0 firmware/roulette-full.bin`
  (this replaces whatever firmware is on it)
- **M5Launcher:** copy `firmware/roulette-app.bin` to the SD card and install it from there
- **From source:** `pio run -t upload`

## Keys while betting

| Key | Action |
|---|---|
| `;` `.` `,` `/` | move half a cell (hold to repeat) |
| `0`-`36` | jump to a number |
| `R` `B` `E` `O` `L` `H` | jump to red, black, even, odd, 1-18, 19-36 |
| `Tab`, `-`, `=` | chip size |
| `Enter` or `Space` | place chip |
| `Backspace` | take back the bet under the cursor |
| `X` | clear all your bets |
| `P` | repeat your last bets |
| `A` | all in on this spot |
| `G` or the G0 button | done, next player |
| `I` | help |
| `Esc` | cash out |

Lines between numbers are bets too: splits, streets, corners, six lines, trios and first four.
`Enter` during the spin skips ahead. `B` on the results screen buys busted players back in.

## Rules

A bet covering n numbers pays 36/n - 1 to 1. On zero, all outside bets lose (no la partage).
There are no table limits. Bankrolls are capped at 999,999,999.

## License

[GPL-3.0](LICENSE)
