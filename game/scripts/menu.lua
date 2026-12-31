-- The girl's bedroom behind the menu, on its camera: everything there moves a little. tools/make_room.py makes
-- the scene.
-- Over the room, the game's title with its golden dust and twinkling stars.
-- Then three cards ask how to play: with the keyboard (or a gamepad), with the body in front of the camera
-- (input.set_body_control) or with the voice (input.set_voice_control). The camera and the microphone only open
-- when their card is chosen; the voice first needs the player's own words. The mouse chooses, or the arrows and Enter (the
-- gamepad's d-pad and south or start). The dream world gets data.chosen, so that game.lua does not ask again.
-- The gear at the bottom left opens the settings: there the player records poses of their own for the camera
-- (body_setup.lua) and words for the voice (voice_setup.lua), and turns the sound on or off (sound.lua; it starts off).
-- Properties: scene (what starts).

local body_setup = require("body_setup")
local voice_setup = require("voice_setup")
local sound = require("sound")

-- The title (tools/make_title.py): a drawing of 544 x 252, shown at TITLE of its size.
local TITLE, TITLE_X, TITLE_Y = 0.97, 0, 30
-- Stars round it: x, y in the drawing, size, how fast they twinkle.
local STARS = {
  { 187, 29, 36, 1.1 }, { 212, 47, 20, 1.7 }, { 361, 30, 34, 1.3 }, { 44, 85, 28, 1.5 }, { 441, 205, 34, 0.9 },
  { 184, 157, 18, 1.9 }, { 232, 50, 13, 2.3 }, { 338, 45, 11, 2.0 }, { 436, 38, 11, 2.6 }, { 499, 81, 12, 2.2 },
  { 516, 93, 13, 1.8 }, { 41, 199, 14, 2.1 }, { 475, 191, 14, 1.6 }, { 20, 141, 11, 2.4 }, { 238, 203, 14, 1.4 },
}
-- The way of the golden dust, as TRAIL in tools/make_title.py: sparks run along it.
local TRAIL = {
  60, 97, 38, 118, 27, 148, 38, 172, 68, 188, 100, 193, 136, 189, 180, 180, 228, 168, 272, 155, 305, 150,
  347, 151, 387, 159, 423, 170, 459, 175, 490, 166, 511, 145, 517, 121, 508, 100, 487, 92,
}
local RUNNERS = 9

local function smooth(t)
  t = math.max(0, math.min(1, t))
  return t * t * (3 - 2 * t)
end

local function along(t)
  local n = #TRAIL / 2 - 1
  local i = math.min(math.floor(t * n), n - 1)
  local f = t * n - i
  local k = i * 2 + 1
  return TRAIL[k] + (TRAIL[k + 2] - TRAIL[k]) * f, TRAIL[k + 1] + (TRAIL[k + 3] - TRAIL[k + 1]) * f
end

local function draw_title(t)
  local shown = smooth((t - 0.6) / 1.4)
  if shown <= 0 then return end
  local top = TITLE_Y + (1 - shown) * 14 + math.sin(t * 0.8) * 2.5
  local function picture(name, alpha)
    ui.image{ src = "ui/" .. name .. ".png", anchor = "top", x = TITLE_X, y = top, w = 544 * TITLE, h = 252 * TITLE, alpha = alpha }
  end
  local function spark(x, y, size, alpha)
    size = size * TITLE
    ui.image{ src = "ui/spark.png", anchor = "top", x = TITLE_X + (x - 272) * TITLE, y = top + y * TITLE - size / 2,
              w = size, h = size, alpha = alpha * shown }
  end
  picture("title_trail", shown * (0.86 + 0.14 * math.sin(t * 1.3)))
  for i = 1, RUNNERS do
    local way = (t * 0.045 + i / RUNNERS) % 1
    local x, y = along(way)
    local bright = smooth(way / 0.1) * smooth((1 - way) / 0.1) * (0.6 + 0.4 * math.sin(t * 5 + i * 2.1))
    spark(x, y + math.sin(t * 2 + i * 1.7) * 3, 9 + i % 3 * 3, bright)
  end
  picture("title", shown)
  for i, s in ipairs(STARS) do
    local k = 0.5 + 0.5 * math.sin(t * s[4] + i * 2.4)
    spark(s[1], s[2], s[3] * (0.78 + 0.32 * k), 0.45 + 0.55 * k)
  end
end

-- The cards: they come when the title is there. Measures for a 1280 x 720 screen, y from its bottom edge.
local CARDS_AT = 2.6                            -- seconds
local CARD_W, CARD_H, GAP, BOTTOM = 276, 88, 30, 56
local CREAM, PALE = "#ffe6b8", "#fbf1dd"
local CARDS = {
  { id = "keyboard", title = "KEYBOARD", line = "Keyboard mode", icon = 58, text = 92 },
  { id = "camera", title = "CAMERA", line = "Camera mode", icon = 54, text = 92 },
  { id = "voice", title = "VOICE", line = "Voice mode", icon = 54, text = 92 },
}

local function card(self, i, x, y, a, dt)
  local c = CARDS[i]
  local clicked, over = false, false
  if a > 0.5 and not self.leaving then
    clicked, over = ui.button{ id = c.id, x = x, y = y, w = CARD_W, h = CARD_H, alpha = 0 }
  end
  if over and not c.over then self.picked = i end   -- the mouse came in
  c.over = over
  c.lit = c.lit + ((self.picked == i and 1 or 0) - c.lit) * (1 - math.exp(-dt * 12))
  local lit, grow = c.lit, c.lit * 3
  x, y = x - grow, y - grow
  local w, h = CARD_W + grow * 2, CARD_H + grow * 2
  ui.panel{ id = c.id .. "_glass", x = x, y = y, w = w, h = h, radius = 15, fill = { 0.50, 0.40, 0.50 }, fill2 = { 0.33, 0.27, 0.42 },
            border = CREAM, border_width = 0, shadow = 10, block = false, alpha = a * (0.66 + 0.14 * lit) }
  ui.panel{ id = c.id .. "_rim", x = x, y = y, w = w, h = h, radius = 15, fill = { 1, 0.93, 0.8, 0.05 + 0.10 * lit }, border = CREAM,
            border_width = 1.2 + lit * 0.8, block = false, alpha = a * (0.6 + 0.4 * lit) }
  ui.image{ src = "ui/play_" .. c.id .. ".png", x = x + grow + 54 - c.icon / 2, y = y + (h - c.icon) / 2, w = c.icon, h = c.icon,
            tint = CREAM, alpha = a }
  local text = x + grow + c.text
  ui.text{ text = c.title, x = text, y = y + grow + 12, w = 180, h = 40, valign = "middle", size = 36, font = "round_bold",
           color = CREAM, shadow = false, alpha = a }
  ui.text{ text = c.no or c.line, x = text, y = y + grow + 48, w = 180, h = 26, valign = "middle", size = 23, font = "round",
           color = PALE, shadow = false, alpha = a }
  return clicked
end

-- Draws the cards; returns the id of the one chosen in this frame.
local function draw_cards(self, dt)
  local a = smooth((self.time - CARDS_AT) / 0.9)
  if a <= 0 then return nil end
  local w, h = ui.size()
  local y = h - BOTTOM - CARD_H + (1 - a) * 18
  ui.text{ text = "CHOOSE HOW TO PLAY", x = 0, y = y - 48, w = w, h = 32, align = "center", valign = "middle", size = 27,
           font = "round_bold", color = CREAM, alpha = a }
  local chosen
  for i, c in ipairs(CARDS) do
    if card(self, i, w / 2 + (i - (#CARDS + 1) / 2) * (CARD_W + GAP) - CARD_W / 2, y, a, dt) then chosen = c.id end
  end
  if a < 0.5 or self.leaving then return nil end
  local before = self.shown_pick
  if input.key_pressed("left") or input.gamepad_pressed("dpad_left") then self.picked = math.max(1, self.picked - 1) end
  if input.key_pressed("right") or input.gamepad_pressed("dpad_right") then self.picked = math.min(#CARDS, self.picked + 1) end
  if input.key_pressed("enter") or input.gamepad_pressed("start") or input.gamepad_pressed("south") then
    chosen = CARDS[self.picked].id
  end
  if before and before ~= self.picked then sound.play("menu_move") end
  self.shown_pick = self.picked
  return chosen
end

-- The gear and what it opens; returns what the player wants to record: "camera", "voice" or nil.
local GEAR, EDGE = 52, 28
local RECORD = { { id = "camera", text = "Set camera actions" }, { id = "voice", text = "Set voice actions" },
                 { id = "sound" } }
local function draw_settings(self)
  local a = smooth((self.time - CARDS_AT) / 0.9)
  if a < 0.5 or self.leaving then return nil end
  local _, h = ui.size()
  local y = h - EDGE - GEAR
  local clicked, over = ui.button{ id = "settings", x = EDGE, y = y, w = GEAR, h = GEAR, circle = true, alpha = 0 }
  if clicked then
    self.settings = not self.settings
    sound.play("menu_choose")
  end
  local lit = over or self.settings
  ui.circle{ x = EDGE, y = y, size = GEAR, fill = { 0.40, 0.32, 0.46 }, border = CREAM, border_width = 1.2,
             alpha = a * (lit and 0.85 or 0.6) }
  ui.image{ src = "ui/settings.png", x = EDGE + 10, y = y + 10, w = GEAR - 20, h = GEAR - 20, tint = CREAM, alpha = a }
  if not self.settings then return nil end
  local w, tall = 262, 52
  local top = h - BOTTOM - CARD_H - 12 - #RECORD * (tall + 10)   -- over the cards
  local chosen
  for _, r in ipairs(RECORD) do
    local id = "set_" .. r.id
    local pressed, on = ui.button{ id = id, x = EDGE, y = top, w = w, h = tall, alpha = 0 }
    ui.panel{ id = id .. "_glass", x = EDGE, y = top, w = w, h = tall, radius = 13, fill = { 0.50, 0.40, 0.50 },
              fill2 = { 0.33, 0.27, 0.42 }, border = CREAM, border_width = 1.2, block = false, alpha = on and 0.95 or 0.8 }
    ui.text{ text = r.text or sound.enabled() and "Sound: on" or "Sound: off", x = EDGE, y = top, w = w, h = tall, align = "center", valign = "middle", size = 25,
             font = "round_bold", color = CREAM, shadow = false }
    if pressed and r.id == "sound" then
      sound.enable(not sound.enabled())
      sound.play("menu_choose")
    elseif pressed then chosen = r.id end
    top = top + tall + 10
  end
  return chosen
end

local function play(self, how)
  if how == "voice" and not self.words then
    self.setup, self.setup_kind, self.play_after = voice_setup.new(), "voice", "voice"
    return
  end
  local on = true
  if how == "camera" then on = input.set_body_control(true)
  elseif how == "voice" then on = input.set_voice_control(true)
  else
    input.set_body_control(false)
    input.set_voice_control(false)
  end
  if not on then
    for _, c in ipairs(CARDS) do
      if c.id == how then c.no = how == "camera" and "No camera here" or "No microphone" end
    end
    return
  end
  self.leaving = true
  fog.clear_cover(0)
  scene.load(self.scene, { chosen = true })
end

function on_start(self)
  self.time = 0
  self.picked = 1
  self.settings = false
  self.setup = nil           -- while the player records poses or words
  self.play_after = nil      -- the card that needed them first
  body_setup.restore()
  self.words = next(voice_setup.restore()) ~= nil
  for _, c in ipairs(CARDS) do c.lit, c.over, c.no = 0, false, nil end
  self.home, self.turn = self.entity:position(), self.entity:rotation()
  self.clouds = {}
  for i = 1, 2 do
    local cloud, light = scene.find("cloud_" .. i), scene.find("light_cloud_" .. i)
    self.clouds[i] = { entity = cloud, home = cloud:position(), light = light, bright = light:light_intensity() }
  end
  -- An empty mist far below the floor: with one set, the engine works out the haze of the moonlight the same way in
  -- every frame, and the beam does not flicker on the curtains.
  fog.set_cover{ x = -50, z = -50, cell = 100, width = 2, depth = 2, values = { 1, 1, 1, 1 }, top = -100, softness = 1,
                 density = 0.001, fade = 0 }
  self.flame, self.lamp = scene.find("flame"), scene.find("light_lamp")
  self.bright = self.lamp:light_intensity()
end

function on_update(self, dt)
  self.time = self.time + dt
  -- Nothing but the player may be heard while words are recorded.
  sound.music(not self.leaving and not (self.setup and self.setup_kind == "voice") and "menu_theme" or nil, self.setup and 0.3 or 1.5)
  sound.listen(input.voice())
  sound.update(dt)
  local t = self.time
  self.entity:set_position(self.home + vec3(math.sin(t * 0.21) * 0.035, math.sin(t * 0.16 + 1) * 0.015, 0))
  self.entity:set_rotation(self.turn + vec3(math.sin(t * 0.13) * 0.15, math.sin(t * 0.21) * 0.45, 0))
  for i, c in ipairs(self.clouds) do
    c.entity:set_position(c.home + vec3(math.sin(t * 0.3 + i * 2) * 0.02, math.sin(t * 0.55 + i * 2.4) * 0.018, 0))
    c.light:set_light_intensity(c.bright * (1 + 0.1 * math.sin(t * 0.7 + i)))
  end
  local flicker = math.sin(t * 7.3) * 0.5 + math.sin(t * 12.7 + 1) * 0.3 + math.sin(t * 3.1) * 0.4
  self.lamp:set_light_intensity(self.bright * (1 + 0.07 * flicker))
  self.flame:set_scale(vec3(1, 1 + 0.09 * flicker, 1))

  if self.setup then         -- it covers the room; the cards must not take the gestures
    if not self.setup:update(dt) then return end
    local how = self.setup.saved and self.play_after
    self.setup, self.settings, self.play_after = nil, false, nil
    self.words = next(voice_setup.restore()) ~= nil
    if how then play(self, how) end
    return
  end
  draw_title(t)
  local record = draw_settings(self)
  if record then
    sound.play("menu_choose")
    self.setup_kind = record
    self.setup = record == "camera" and body_setup.new() or voice_setup.new()
    return
  end

  local how = draw_cards(self, dt)
  if how then
    sound.play("menu_choose")
    play(self, how)
  end
end
