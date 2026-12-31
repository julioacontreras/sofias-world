# Sofia's World

A 2.5D platformer: JSON scenes and Lua scripts, no C++. `scenes/menu.json` starts it (Sofia's bedroom),
`scenes/dream_world.json` is the level, `scenes/main.json` the first, straight level.

## Run and check

From the repository's root:

    ./build/Release/engine/engine game
    ./build/Release/engine/engine game --headless --frames 300 --size 1280x720 --screenshot /tmp/shot.png
    ./build/Release/engine/engine game --scene scenes/dream_world.json

Scenes, scripts and assets reload while the game runs. Look at a screenshot after each visual change, and at the log
for warnings. The Lua API is in `engine/scripting/README.md`.

## Where things are

- Each script starts with a comment that explains it. `path.lua` is the lane all the characters move on.
- `tools/make_*.py` generate most props, the title and the icons, and write some of them into the scenes: change the
  generator, not only its output. `make_title.py` needs numpy; the `*_cloth` one runs in Blender.
- `SOUNDS.md` lists the sounds. `assets/` is not in git: make the stand-ins with `python3 -I tools/generate_sounds.py`
  (from the root).

## Rules

- Never commit `saves/`, and never put it in a package: it can hold the poses and words that a person recorded.
- `"saves": "user"` in `main.json` keeps saves in the user's data folder, because an installed game cannot write
  beside itself.
