# What a play left through the Esc menu leaves behind

The cabinet has no way out of a play but its end, so much of the game's own
cleaning up sits at the end of that road: the result screens give the card
back, and the game over screen's destructor (`clGameOver`) gets the machine ready for
the next player. The port's menu ([menu.md](menu.md)) leaves from anywhere.
`port/tools/leave_check.py` finds what such a play leaves behind
(2027-01-01, Linux without graphics).

    python3 port/tools/link_census.py game sound ui util resource triforce sysdolphin --link
    export MKGP2PC_FRAME_CLOCK=1
    python3 port/tools/leave_check.py --iso ISO --record plain     # then buy card cont ta cup demo test
    python3 port/tools/leave_check.py --iso ISO --what card        # leave that kind of play everywhere

- `--record` plays one kind of play to its own end and keeps all static variables of
  `src/game` at two places: 200 frames into the title, and 30 frames into the
  race of a play without a card. Both are kept from before the play too, just
  after the program's start. The kinds: a coin, a card bought, that
  card used, coins enough for more races, time attack, the Rainbow cup's round 4 (prizes,
  challenge, staff roll), the attract loop, the test menu.
- `--what` starts that kind of play again and again, leaves it each time a
  little later (at every change of the screen, 45 and 200 frames after it, and every
  `--every` frames), and looks at the same two places. A word that holds
  something it held in none of the records is listed, with where the play was left.
  The game's heap is printed after each.
- `--row` leaves by another row of the menu; `--finish` then plays on to the end.
- Records count for one build of the program (the variables move).
- `--part 0/3` and another `--control` let several copies share the work.

A list is never empty: counters of spoken lines, the last item model on each kart
slot and the like keep their last value after a play that ended by itself too, only
another one. What matters is a value that reaches the next play.

## Found and repaired

1. **The card stayed in the unit.** The result screens eject it. After a play that was left, the
   next play found a card inside and went on with it: no card put in, no card
   sold, the name, the cup progress and the items of the player before. Now the
   unit lets go of it when the title comes (`mkgp2pc_card_give_back`, log
   `card: given back`). It holds what was last written: a race is
   written at the end of its result screens, so one left before that is not on it. A card that was just bought and never written is
   gone with the play. The other rows (class, character, cup) go on with the card, as the
   game's continue does.
2. **Races in a row.** After a continue, `g_roundCount`, `g_prevRaceResult` and
   `g_cc150RaceCount` stayed. The next player's first race counted as a
   third one for the titles, and at 150cc for the coins of its place (`CoinMilage.cpp`, another
   row of the table).
3. **The kart.** `g_kartVariant` stayed at the one the card player had chosen: the next player, without a
   card, drove it (the tachometer's top speed 195.4 in place of 190.4).
4. **The queued printing of the card's face** (`g_namePrintStep`) stayed half done.
5. **Memory.** The continue screen's scene (`clRsContinue`) was deleted without the
   screen inside it: 35 to 60 KB of the game's heap each time.
6. **The title of the race before.** From the results to the class, character or cup
   selection, `g_titleResultDetermined` stayed set and the race was not counted. The
   menu now does there what the yes on the continue screen does (`RankLog_FinishRound`,
   `g_raceCounter`).
7. **Sound.** Left on a result screen, its voice or music went on over the silent
   title, for 3 s after a race and without an end after the cup's last round. Everything is
   stopped first now.

8. **The test menu.** Its destructor starts a sprite preload list for the
   start of the machine that follows on the cabinet. Left for the title,
   the list stayed and the attract loop kept every picture it loaded, until
   the heap was full and the parts-sales screen waited for room for ever
   (census.md section 138). Ended where the test menu is left, with the
   counting of coins it had stopped.

1 to 4 are in `port/patches/parts/clFlow.inc` (`PortForgetPlay`, as the title is made), 5 in
`clRsContinue.cpp.patch`, 6 and 7 where the menu's request is taken and 8 where the test menu is left
(`FlowDispatcher.cpp.patch`, `parts/FlowDispatcher.inc`). A play that ends by itself meets
nothing of this: it has all been done by then.

The heap's numbers in the last lines move by themselves while the title stands
(about 500 frames after it came up the attract loop's own screens are read, and
the 2,104,320 bytes in 192 blocks become 7 MB in 2,338): a play left right at
its end can show that, and it is not a leak.

## With a card in a linked versus

`port/tools/vs_leave.py`: two linked copies with a card each, one leaves to the
title, the other gets the link error screen and leaves that the same way. Left at the card
entry (card still at the slot, just taken in), the character selection, the loading, in
the race, at the goal, on the result screen and 10 s into it. Each time:

- Both cards came out of the units, whole, with every value as it went in: in a versus
  nothing is written before the end of the result screens. So a race left even on
  the results counts for neither card, no WIN, LOSE or coins (the card that the cable or the power
  goes away from on the cabinet does not have it either).
- The next versus linked, both copies agreed on the ranks, and each card counted exactly that one game.

Before the card was given back, it stayed in the unit, and the next play, whoever's it was, wrote it.
