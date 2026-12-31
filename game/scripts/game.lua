-- Chooses the on-screen prompt (prompts.lua draws it). At the start it teaches to move and to
-- run, and at the first obstacle to jump; each stays until the player does it or clicks its key. At the
-- word puzzle (puzzle.lua) the first box teaches W: once to lift it, once to put it down. That W also
-- works on the lever and the bear is left for the player to discover: no prompt there, on purpose.
-- At the goal it shows the time.
-- Enter (or gamepad start) at the goal plays the level again.
-- The menu (menu.lua) has asked how to play; a game started in this scene asks first: with the keyboard (or
-- a gamepad; just starting to play chooses it), with the voice if the player has recorded words in the menu
-- (voice_setup.lua), or with the camera, which only opens then (input.set_body_control): lean to walk, lean more to run, jump to
-- jump, one hand up for W, both hands up to play again. Then the prompts show the gestures and
-- body_hud.lua the player. Poses the player has recorded in the menu (body_setup.lua) replace those gestures.
-- With the voice (input.set_voice_control) she walks on until another word; voice_hud.lua shows what was heard.
-- C changes between them at any time; the keyboard always works.
-- Properties: scene, this level's file, to play it again; jump_from and jump_to, the stretch of the
-- lane (path.lua) before and over the first obstacle, where the jump is taught.

local prompts = require("prompts")
local body_hud = require("body_hud")
local body_setup = require("body_setup")
local voice_hud = require("voice_hud")
local voice_setup = require("voice_setup")
local sound = require("sound")

local MOVE = { text = "To move", full = true, wait = 0.4,
               keys = { { id = "left", icon = "arrow_left" }, { id = "right", icon = "arrow_right" } } }
local JUMP = { text = "To jump", keys = { { id = "jump", icon = "arrow_up" } } }
local RUN = { text = "To run", wait = 0.8, together = true,
              keys = { { id = "run", letter = "Q" }, { id = "run_right", icon = "arrow_right" } } }
local BOX = {                -- by the puzzle's action
  lift = { text = "To lift the box", keys = { { id = "puzzle", letter = "W" } } },
  drop = { text = "To put it down", keys = { { id = "puzzle", letter = "W" } } },
}

local CHOOSE = { text = "How do you want to play?", full = true, wait = 0.4 }
local WAYS = { { id = "keyboard", icon = "keyboard", caption = "Keyboard" }, { id = "camera", icon = "camera", caption = "Camera" },
               { id = "voice", icon = "microphone", caption = "Voice" } }   -- the last one only with recorded words
-- The same prompts for who plays with the camera.
local BODY = {
  [MOVE] = { text = "Lean to walk", wait = 0.4, keys = MOVE.keys },
  [JUMP] = { text = "Jump!", keys = JUMP.keys },
  [RUN] = { text = "Lean more to run", wait = 0.8, keys = { { id = "run", icon = "arrow_right" } } },
  [BOX.lift] = { text = "Raise a hand to lift the box", width = 420, keys = { { id = "puzzle", icon = "hand" } } },
  [BOX.drop] = { text = "Raise a hand to put it down", width = 420, keys = { { id = "puzzle", icon = "hand" } } },
}

-- And for who plays with the voice; an action without a word keeps the keyboard's prompt.
local VOICE = {
  [MOVE] = { text = "Say your word to walk", needs = { "walk_left", "walk_right" }, wait = 0.4, width = 380, keys = MOVE.keys },
  [JUMP] = { text = "Say your word to jump", needs = { "jump" }, width = 380, keys = { { id = "jump", icon = "microphone" } } },
  [RUN] = { text = "Say your word to run", needs = { "run" }, wait = 0.8, width = 380, keys = { { id = "run", icon = "microphone" } } },
  [BOX.lift] = { text = "Say your word to lift the box", needs = { "use" }, width = 460, keys = { { id = "puzzle", icon = "microphone" } } },
  [BOX.drop] = { text = "Say your word to put it down", needs = { "use" }, width = 460, keys = { { id = "puzzle", icon = "microphone" } } },
}

local function voice_prompt(prompt, words)
  local voice = VOICE[prompt]
  for _, action in ipairs(voice and voice.needs or {}) do
    if not words[action] then return prompt end
  end
  return voice or prompt
end

local GESTURES = {}           -- what they say with the engine's gestures
for prompt, body in pairs(BODY) do GESTURES[prompt] = body.text end

-- Whoever has recorded poses (body_setup.lua) is told to use those.
local function name_poses(own)
  local walk, run = own.walk_left or own.walk_right, own.run_left or own.run_right
  BODY[MOVE].text = walk and "Your pose to walk" or GESTURES[MOVE]
  BODY[RUN].text = run and "Your pose to run" or GESTURES[RUN]
  BODY[JUMP].text = own.jump and "Jump, or your pose!" or GESTURES[JUMP]
  BODY[BOX.lift].text = own.use and "Your pose to lift the box" or GESTURES[BOX.lift]
  BODY[BOX.drop].text = own.use and "Your pose to put it down" or GESTURES[BOX.drop]
end

local function clock(seconds)
  if seconds < 60 then return string.format("%.1f s", seconds) end
  return string.format("%d:%04.1f", math.floor(seconds / 60), seconds % 60)
end

function on_start(self)
  self.prompts = prompts.new()
  self.learned = {}
  self.carrying = false      -- she had a box over her head in the last frame
  self.finish = nil          -- the prompt at the goal
  self.hud = body_hud.new()
  self.own = body_setup.restore()
  name_poses(self.own)
  self.words = voice_setup.restore()
  self.can_speak = next(self.words) ~= nil
  self.voice_hud = voice_hud.new()
  -- The microphone listens since the menu: it measures the room again once the music sounds, or words get lost in it.
  local speaking = input.voice() ~= nil
  self.measure = speaking and sound.enabled() and 1.5 or nil
  sound.music("dream_loop", speaking and 1 or 3)
  sound.loop("wind", true)
  input.release_voice()      -- what she was told before does not go on here
  CHOOSE.keys = { WAYS[1], WAYS[2], self.can_speak and WAYS[3] or nil }
  -- Playing again keeps the choice.
  self.chosen = input.body() ~= nil or input.voice() ~= nil or scene.data().chosen == true
end

function on_message(self, name, payload)
  if name == "course_complete" then
    self.finish = { text = "Sweet dreams!   " .. clock(payload.time), low = true, wait = 17, width = 440,
                    keys = { { id = "quit", icon = "cross", caption = "Quit" },
                             { id = "again", icon = "again", caption = "Again" } } }
    BODY[self.finish] = { text = self.finish.text, low = true, wait = 17, width = 440,
                          keys = { self.finish.keys[1], { id = "again", icon = "hand", caption = self.own.again and "Your pose" or "Both hands" } } }
    VOICE[self.finish] = { text = self.finish.text, needs = { "again" }, low = true, wait = 17, width = 440,
                           keys = { self.finish.keys[1], { id = "again", icon = "microphone", caption = "Your word" } } }
  end
end

local function choose(self, bear, puzzle)
  if self.finish then return self.finish end
  if not self.chosen then return CHOOSE end
  if puzzle and puzzle.action then
    local box = BOX[puzzle.action]
    return box and not self.learned[box] and box or nil
  end
  if bear and (bear.near or bear.phase ~= "waiting") then return nil end
  if not self.learned[MOVE] then return MOVE end
  if self.at_obstacle and not self.learned[JUMP] then return JUMP end
  if not self.learned[RUN] and not self.at_puzzle then return RUN end
end

function on_update(self, dt)
  sound.listen(input.voice())
  sound.update(dt)
  if self.measure then
    self.measure = self.measure - dt
    if self.measure <= 0 then
      self.measure = nil
      local voice = input.voice()
      if voice and (voice.state == "ready" or voice.state == "calibrating") then
        input.set_voice_control(false)
        input.set_voice_control(true)
      end
    end
  end
  local girl, bear = scene.find("girl"), scene.find("bear")
  local player = girl and girl:script()
  bear = bear and bear:script()
  local puzzle = scene.find("puzzle")
  puzzle = puzzle and puzzle:script()
  if not player or not player.read_input then return end

  local body = input.body()
  if input.key_pressed("c") then
    self.chosen = true
    -- The keyboard, the camera, the voice and round again; what is not there is passed over.
    local speaking = input.voice() ~= nil
    if body then input.set_body_control(false) end
    if speaking then input.set_voice_control(false)
    elseif not (not body and input.set_body_control(true)) and self.can_speak then input.set_voice_control(true) end
    body = input.body()
  end
  self.hud:update(dt, body)
  local voice = input.voice()
  self.voice_hud:update(dt, voice)
  local words = voice ~= nil and voice.state ~= "denied" and voice.state ~= "failed"
  -- Without a camera to play with, the prompts are the keyboard's.
  local gestures = body ~= nil and body.state ~= "denied" and body.state ~= "failed"

  local dir, run, jump = player.read_input()
  if dir ~= 0 or run or jump or player.autoplay then self.chosen = true end
  if dir ~= 0 then self.learned[MOVE] = true end
  self.at_obstacle = player.s >= self.jump_from and player.s <= self.jump_to
  if jump and self.at_obstacle then self.learned[JUMP] = true end
  if run and dir ~= 0 then self.learned[RUN] = true end
  self.at_puzzle = puzzle and player.s > puzzle.first - 1.5 and player.s < puzzle.last + 1.5
  local carrying = puzzle ~= nil and puzzle.carried ~= nil
  if carrying and not self.carrying then self.learned[BOX.lift] = true end
  if self.carrying and not carrying then self.learned[BOX.drop] = true end
  self.carrying = carrying

  local asked = choose(self, bear, puzzle)
  if gestures and asked == MOVE and body.state ~= "ready" then asked = nil end   -- the corner says what to do
  if words and asked == MOVE and voice.state ~= "ready" then asked = nil end
  local prompt = gestures and asked and BODY[asked] or asked
  if words and asked then prompt = voice_prompt(asked, self.words) end
  local clicked = self.prompts:update(dt, prompt)
  if clicked == "puzzle" then
    puzzle.use()
  elseif clicked == "keyboard" or clicked == "camera" or clicked == "voice" then
    self.chosen = true
    if clicked == "camera" then input.set_body_control(true) end
    if clicked == "voice" then input.set_voice_control(true) end
  elseif clicked == "quit" then
    game.quit()
  elseif clicked and clicked ~= "again" then
    self.learned[asked] = true
  end
  if self.again then   -- the finale has cleared its sky by now
    self.again = self.again - 1
    if self.again == 0 then scene.load(self.scene, { chosen = true }) end
  elseif self.finish and (clicked == "again" or input.key_pressed("enter") or input.gamepad_pressed("start")) then
    self.again = 3     -- frames
    scene.broadcast("play_again")
  end
end
