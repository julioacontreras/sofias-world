-- Playing with the voice: in the corner, how loud the microphone hears the player, and a line with the word that was
-- just understood, or else what she is doing because of the last one.
--
--   local hud = require("voice_hud").new()
--   hud:update(dt, input.voice())     every frame; nil (the microphone is off) draws nothing
--   require("voice_hud").meter(x, y, w, voice)     only the meter

local W, H, MARGIN = 240, 84, 28
local BACK, WHITE, GOLD, OFF = "#3a1f24", "#ffffff", "#ffd27a", "#c9bcc2"
local BARS = 20
local SAYS = {
  starting = "Waiting for the microphone",
  denied = "The microphone is not allowed",
  failed = "There is no microphone",
  calibrating = "Silence, please...",
}
local HEARD = { walk_left = "Left", walk_right = "Right", run = "Run", stop = "Stop", jump = "Jump", use = "Use", again = "Again" }

-- A row of dots, golden while a word is heard.
local function meter(x, y, w, voice)
  local step = w / BARS
  local size = step * 0.62
  for i = 1, BARS do
    local lit = voice.level * BARS >= i - 0.5
    ui.circle{ x = x + (i - 1) * step + (step - size) / 2, y = y, size = size,
               fill = lit and (voice.speaking and GOLD or WHITE) or OFF, alpha = lit and 1 or 0.45 }
  end
end

local Hud = {}
Hud.__index = Hud

local function doing(voice)
  if voice.move == 0 then return nil end
  return (voice.run and "Running" or "Walking") .. (voice.move > 0 and " right" or " left")
end

function Hud:update(_, voice)
  if not voice then return end
  local _, h = ui.size()
  local left, top = MARGIN, h - MARGIN - H
  ui.panel{ id = "voice", x = left, y = top, w = W, h = H, fill = BACK, border_width = 0, radius = 16, block = false, alpha = 0.6 }
  local heard = voice.heard and HEARD[voice.heard]
  ui.text{ text = SAYS[voice.state] or heard or doing(voice) or "Listening", x = left, y = top + 8, w = W, h = 40, align = "center",
           valign = "middle", size = 24, font = "hand", color = heard and GOLD or WHITE, shadow = false }
  meter(left + 16, top + 54, W - 32, voice)
end

return { new = function() return setmetatable({}, Hud) end, meter = meter, says = SAYS }
