-- Records the player's own words for playing with the voice: a black screen with the action's name; the player
-- says a word for it TAKES times, any word in any language. A word that sounds like another action's is refused.
-- At the end the player tries them, and saves them or starts again. An action that is skipped has no word: the
-- keyboard still does it. It keeps how a word sounds in numbers, never the sound.
--
--   local setup = require("voice_setup").new()
--   setup:update(dt)     every frame; true when it is over; setup.saved tells whether the words were saved
--   require("voice_setup").restore()     hands the saved words to the engine and returns them, by action
--
-- Only the mouse and the keyboard work here: words would press the buttons by themselves.

local setup_ui = require("setup_ui")
local voice_hud = require("voice_hud")

local FILE = "voice_actions"
local TAKES = 3
local SAME = 1.15                               -- input.voice_difference: a take farther than this is not the same word
local CLOSE = 0.9                               -- nearer than this to another action's word: too easy to confuse
local GOT = 0.8                                 -- seconds between a word that is done and the next action
local TOLD = 2.6                                -- seconds that a message stays
local ACTIONS = {
  { id = "walk_left", name = "WALK LEFT", note = "She walks on until you say another word" },
  { id = "walk_right", name = "WALK RIGHT", note = "She walks on until you say another word" },
  { id = "run", name = "RUN" }, { id = "stop", name = "STOP" },
  { id = "jump", name = "JUMP", note = "A short word is best: she jumps when it ends" },
  { id = "use", name = "USE" }, { id = "again", name = "PLAY AGAIN" },
}
local button, line, WHITE, DIM, GOLD = setup_ui.button, setup_ui.line, setup_ui.WHITE, setup_ui.DIM, setup_ui.GOLD

local function restore()
  local data = storage.load(FILE)
  local actions = type(data) == "table" and data.version == 1 and data.actions or {}
  local ok, message = pcall(input.set_voice_actions, actions)
  if ok then return actions end
  log.warn("The saved voice actions are not usable: " .. tostring(message))
  input.set_voice_actions(nil)
  return {}
end

local Setup = {}
Setup.__index = Setup

local function start_again(self)
  self.step, self.taken, self.takes, self.wrong = 1, {}, {}, 0
  self.got, self.message, self.failed, self.trying = nil, nil, nil, false
  input.set_voice_actions(nil)
end

local function new()
  local self = setmetatable({ saved = false }, Setup)
  start_again(self)
  self.on = input.set_voice_control(true)
  return self
end

local function close()
  input.set_voice_control(false)
  restore()
  return true
end

local function next_step(self)
  self.step = self.step + 1
  self.takes, self.wrong, self.got, self.message = {}, 0, nil, nil
end

local function tell(self, message)
  self.message, self.told = message, TOLD
end

-- The action that already has a word like this one.
local function same_as(self, word)
  for _, action in ipairs(ACTIONS) do
    for _, take in ipairs(self.taken[action.id] or {}) do
      if input.voice_difference(word, take) < CLOSE then return action.name end
    end
  end
end

local function record(self, word)
  local other = same_as(self, word)
  if other then
    self.takes, self.wrong = {}, 0
    return tell(self, "Sounds like " .. other .. ": choose another word")
  end
  for _, take in ipairs(self.takes) do
    if input.voice_difference(word, take) > SAME then
      self.wrong = self.wrong + 1
      if self.wrong < 2 then return tell(self, "That sounded different: say the same word") end
      self.takes = {}   -- perhaps the first one was the bad one
      break
    end
  end
  self.wrong, self.message = 0, nil
  self.takes[#self.takes + 1] = word
  if #self.takes == TAKES then
    self.taken[ACTIONS[self.step].id] = self.takes
    self.got = GOT
  end
end

-- One dot for each take.
local function draw_takes(x, y, count)
  for i = 1, TAKES do
    ui.circle{ x = x + (i - (TAKES + 1) / 2) * 52 - 15, y = y, size = 30, fill = i <= count and GOLD or "#3a3540" }
  end
end

-- At the end: every action lights up when its word is heard.
local function draw_actions(self, y, heard)
  local w = ui.size()
  local wide, gap = 158, 12
  local left = (w - #ACTIONS * wide - (#ACTIONS - 1) * gap) / 2
  for i, action in ipairs(ACTIONS) do
    local x, lit, has = left + (i - 1) * (wide + gap), heard == action.id, self.taken[action.id] ~= nil
    ui.panel{ id = "try_" .. action.id, x = x, y = y, w = wide, h = 64, radius = 14, fill = lit and GOLD or "#2b2730",
              border = lit and GOLD or DIM, border_width = 1.5, block = false, alpha = has and 1 or 0.4 }
    ui.text{ text = action.name, x = x, y = y, w = wide, h = 64, align = "center", valign = "middle", size = 22, font = "round_bold",
             color = lit and "#1a1518" or WHITE, shadow = false, alpha = has and 1 or 0.4 }
  end
end

function Setup:update(dt)
  local w, h, bottom = setup_ui.screen()
  local voice = input.voice()
  if not self.on or not voice or voice.state == "denied" or voice.state == "failed" then
    line(voice and voice_hud.says[voice.state] or "There is no microphone", h / 2 - 40, 40, WHITE, "round_bold")
    if button("setup_back", "Back", w / 2 - 80, bottom, 160) or input.key_pressed("backspace") then return close() end
    return false
  end
  if self.message then
    self.told = self.told - dt
    if self.told <= 0 then self.message = nil end
  end

  local ready = voice.state == "ready"
  local action = ACTIONS[self.step]
  if not action then
    if not self.trying then
      self.trying = true
      input.set_voice_actions(self.taken)
    end
    local any = next(self.taken) ~= nil
    line(any and "TRY YOUR WORDS" or "NO WORDS YET", 60, 58, WHITE, "round_bold")
    line(self.failed or any and "Say them. If one is not understood, try again" or "Try again, and say a word for each action", 150, 28,
         self.failed and GOLD or DIM)
    draw_actions(self, h / 2 - 90, voice.heard)
    voice_hud.meter(w / 2 - 200, h / 2 + 50, 400, voice)
    if button("setup_again", "Try again", any and w / 2 - 210 or w / 2 - 100, bottom, 200) then
      start_again(self)
    elseif any and (button("setup_save", "Save", w / 2 + 10, bottom, 200, true) or input.key_pressed("enter")) then
      local ok, message = storage.save(FILE, { version = 1, actions = self.taken })
      if ok then
        self.saved = true
        return close()
      end
      log.warn("The voice actions are not saved: " .. tostring(message))
      self.failed = "They could not be saved"
    end
  else
    if self.got then
      self.got = self.got - dt
      if self.got <= 0 then next_step(self) end
    elseif ready and voice.word then
      record(self, voice.word)
    end
    action = ACTIONS[self.step] or action
    local says = not ready and voice_hud.says[voice.state] or self.got and "Got it!" or self.message
      or #self.takes == 0 and "Say a word for it" or "Say it again"
    line(self.step .. " / " .. #ACTIONS, 40, 22, DIM)
    line(action.name, 80, 72, WHITE, "round_bold")
    line(says, 196, 32, (self.got or self.message) and GOLD or WHITE)
    draw_takes(w / 2, h / 2 - 50, self.got and TAKES or #self.takes)
    voice_hud.meter(w / 2 - 200, h / 2 + 50, 400, voice)
    if action.note then line(action.note, bottom - 56, 24, DIM) end
    if button("setup_skip", "Skip", w / 2 - 80, bottom, 160) and not self.got then next_step(self) end
  end
  if button("setup_back", "Back", 28, bottom, 130) or input.key_pressed("backspace") then return close() end
  return false
end

return { new = new, restore = restore }
