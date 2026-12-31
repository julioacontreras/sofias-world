# Sounds

The sound files are not in the repository: the licences of the tools that make them do not allow offering them as
separate files. They go in `assets/sounds/` (ignored by git) and inside the packaged game. Without them the game works
in silence. Keep a copy elsewhere: they cannot be made again exactly.

- Stand-ins, to work without the real ones: `python3 -I tools/generate_sounds.py`. It never replaces a file of this game.
- `scripts/sound.lua` says where each one is used and how loud. Effects are `.wav`, mono. Music is `.flac` (the
  stand-ins are `.wav`) and is looked for first as `.flac`.
- The sound starts off; the gear in the menu turns it on, and that is remembered.

## What each file is

Write here the tool, the prompt, the date and the plan it was made with, when the real one replaces the stand-in.

| File | What it is | Made with |
|---|---|---|
| `menu_theme` | Menu, loop: slow fairy-tale Christmas waltz, wordless children's choir, celesta, music box, strings | stand-in |
| `dream_loop` | Level, loop: light and steady, instrumental, never a choir | stand-in |
| `finale` | End, once: hushed at first; its climax at 14.9 s, when the bouquet of fireworks bursts | stand-in |
| `wind`, `bridge_shake` | Loops: soft wind; the bridge trembling | stand-in |
| `menu_move`, `menu_choose` | Menu | stand-in |
| `jump_1..3`, `land_1..3`, `fall`, `bounce` | The girl, and the bouncy pillow | stand-in |
| `bear_up`, `bear_jump`, `bear_land`, `bear_happy`, `bear_scared` | The bear | stand-in |
| `box_lift`, `box_drop`, `lever`, `right`, `wrong`, `gate`, `lift` | The puzzle, the gate and the lift | stand-in |
| `brick_1..4`, `bridge_rebuild` | The bridge | stand-in |
| `rocket_1..2`, `firework_1..3`, `bouquet` | The fireworks | stand-in |

## Playing with the voice

There is no echo cancellation: the microphone hears the game through the loudspeakers. Measured on 2026-12-31 with
`ENGINE_VOICE_REPLAY`, two synthetic voices and 84 words, stand-in music and effects mixed in. The columns are how loud the
game would reach the microphone at full volume, compared with the voice:

| Volume while playing with the voice (music, effects) | 10 dB below the voice | As loud as the voice |
|---|---|---|
| 0.35, 0.40 | 81 of 84 | 30 |
| 0.20, 0.25 | 83 | 60 |
| **0.12, 0.15** (used) | **84** | **79** |

The game never set off an action by itself. If the music begins after the microphone has measured the room, words are
lost, so `game.lua` measures again once it sounds. Measure again with the real music, and with a real room.
