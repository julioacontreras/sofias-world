-- Every sound of the game: the only script that calls audio.play. The files are in assets/sounds/, which is not in
-- the repository (SOUNDS.md says what each one is and where it comes from); the game also works without them.
--
--   local sound = require("sound")
--   sound.play(name, [position])      an effect of EFFECTS; at a position of the world it is heard from there
--   sound.loop(name, on)              an effect of LOOPS, while `on`; may be called every frame
--   sound.music(name, [seconds])      one of MUSIC, or nil for none; the one before fades out. Also every frame
--   sound.listen(voice)               what input.voice() returns, every frame: the microphone hears the
--                                     loudspeakers, so all is quiet while the player plays with the voice
--   sound.update(dt)                  every frame, from one script of the scene
--   sound.enabled(), sound.enable(on) whether the player wants sound: off until the settings of the menu (menu.lua)
--                                     turn it on; it is remembered

local FOLDER = "assets/sounds/"

-- files: how many versions there are (name_1.wav, name_2.wav...; without it, name.wav). every: seconds before it can
-- start again. near: metres up to which it is at its full volume.
local EFFECTS = {
  menu_move = { volume = 0.35 }, menu_choose = { volume = 0.6 },
  jump = { volume = 0.45, files = 3 }, land = { volume = 0.4, files = 3 },
  fall = { volume = 0.6 }, bounce = { volume = 0.8 },
  bear_up = { volume = 0.6 }, bear_jump = { volume = 0.5 }, bear_land = { volume = 0.7 },
  bear_happy = { volume = 0.6, every = 4 }, bear_scared = { volume = 0.6, every = 3 },
  box_lift = { volume = 0.5 }, box_drop = { volume = 0.6, every = 0.15 }, lever = { volume = 0.6 },
  right = { volume = 0.7 }, wrong = { volume = 0.5 }, gate = { volume = 0.7 }, lift = { volume = 0.6 },
  brick = { volume = 0.5, files = 4, every = 0.1 }, bridge_rebuild = { volume = 0.6 },
  rocket = { volume = 0.35, files = 2, every = 0.1, near = 250 },
  firework = { volume = 0.7, files = 3, every = 0.08, near = 250 },
  bouquet = { volume = 1.0, every = 1, near = 250 },
}
local LOOPS = {
  wind = { volume = 0.5, bus = "ambient", fade = 3 },
  bridge_shake = { volume = 0.6, bus = "sfx", fade = 0.3 },
}
-- voice: how loud it is while the player plays with the voice, measured with words mixed with the game (SOUNDS.md). The
-- music has to sound already when the microphone measures the room (game.lua): if it begins later, words are lost.
-- No choir in dream_loop: that is what sounds most like words.
local MUSIC = {
  menu_theme = { volume = 1, loop = true, voice = 0 },
  dream_loop = { volume = 0.8, loop = true, voice = 0.12 },
  finale = { volume = 1, loop = false, voice = 0.12 },
}
local VOICE_EFFECTS = 0.15
local QUIET, BACK = 0.3, 2    -- seconds to become quiet, and to come back

local NEAR, FAR = 12, 10      -- metres; and how many times `near` until it is not heard
local CHANGE = 0.06           -- of the pitch

local SETTINGS = "sound"
local saved = storage.load(SETTINGS)
local enabled = type(saved) == "table" and saved.on == true
local master = enabled and 1 or 0
if audio.available() then audio.set_bus_volume("master", master) end

local missing = {}            -- names without a file
local played = {}             -- effect: when it last started
local running = {}            -- loops and music by name: { voice, gain, want, fade, desc }
local current = nil           -- the music that is wanted
local clock = 0
local speaking = false        -- the player plays with the voice
local effects = 1             -- how loud they are now

local pending = {}            -- loaded one each frame, so that no effect starts late
for name, d in pairs(EFFECTS) do
  for i = 1, d.files or 1 do pending[#pending + 1] = { name = name, file = d.files and name .. "_" .. i or name } end
end
for name in pairs(LOOPS) do pending[#pending + 1] = { name = name, file = name } end

local sound = {}

-- audio.play raises an error for a file that is not there.
local function start(name, file, options)
  if missing[name] or not audio.available() then return nil end
  local ok, voice = pcall(audio.play, FOLDER .. file, options)
  if ok then return voice end
  return nil, voice
end

function sound.play(name, position)
  local d = EFFECTS[name] or error("sound.play: there is no effect " .. tostring(name), 2)
  if played[name] and clock - played[name] < (d.every or 0.03) then return end
  played[name] = clock
  local options = { volume = d.volume * effects, pitch = 1 + random.range(-CHANGE, CHANGE) }
  if position then
    options.position = position
    options.min_distance = d.near or NEAR
    options.max_distance = options.min_distance * FAR
  end
  local file = d.files and name .. "_" .. math.min(d.files, math.floor(random.range(1, d.files + 1))) or name
  local _, why = start(name, file .. ".wav", options)
  if why then missing[name] = true end
end

local function run(name, d, on, fade)
  local r = running[name]
  if not r then
    if not on or missing[name] then return end
    r = { gain = 0, desc = d }
    running[name] = r
  end
  r.want, r.fade = on and 1 or 0, fade
end

function sound.loop(name, on)
  local d = LOOPS[name] or error("sound.loop: there is no loop " .. tostring(name), 2)
  run(name, d, on, d.fade)
end

function sound.music(name, seconds)
  if name == current then return end
  if name and not MUSIC[name] then error("sound.music: there is no music " .. tostring(name), 2) end
  if current then run(current, MUSIC[current], false, seconds or 1.5) end
  current = name
  if name then run(name, MUSIC[name], true, seconds or 1.5) end
end

function sound.enabled() return enabled end

function sound.enable(on)
  enabled = on
  local ok, message = storage.save(SETTINGS, { on = on })
  if not ok then log.warn("The sound setting is not saved: " .. tostring(message)) end
end

function sound.listen(voice)
  speaking = voice ~= nil and voice.state ~= "denied" and voice.state ~= "failed"
end

local function approach(v, target, step)
  return v + math.clamp(target - v, -step, step)
end

local function begin(name, r)
  local options = { volume = 0, bus = r.desc.bus or "music", loop = r.desc.loop ~= false }
  if r.desc.bus then return start(name, name .. ".wav", options) end
  options.stream = true
  local voice = start(name, name .. ".flac", options)
  if voice then return voice end
  return start(name, name .. ".wav", options)      -- the stand-ins of tools/generate_sounds.py
end

function sound.update(dt)
  clock = clock + dt
  -- Everything goes on while it is off, unheard, so that it can come back at any moment.
  local wanted = enabled and 1 or 0
  if master ~= wanted and audio.available() then
    master = approach(master, wanted, dt / QUIET)
    audio.set_bus_volume("master", master)
  end
  local next_file = table.remove(pending)
  if next_file then
    local voice, why = start(next_file.name, next_file.file .. ".wav", { volume = 0 })
    if voice then voice:stop() elseif why then missing[next_file.name] = true end
    if #pending == 0 and next(missing) then
      local names = {}
      for name in pairs(missing) do names[#names + 1] = name end
      table.sort(names)
      log.warn("No sound in " .. FOLDER .. " (see SOUNDS.md) for: " .. table.concat(names, ", "))
    end
  end

  effects = approach(effects, speaking and VOICE_EFFECTS or 1, dt / (speaking and QUIET or BACK))

  for name, r in pairs(running) do
    r.gain = approach(r.gain, r.want, dt / math.max(r.fade, 0.01))
    if not r.voice and r.want > 0 and not r.over then
      local why
      r.voice, why = begin(name, r)
      if why then missing[name], r.over = true, true end
    end
    if r.voice then
      -- Eased too: C changes the way to play in the middle of the game.
      local share = speaking and (r.desc.bus and VOICE_EFFECTS or r.desc.voice) or 1
      r.share = approach(r.share or share, share, dt / (share < (r.share or share) and QUIET or BACK))
      r.voice:set_volume(r.desc.volume * r.gain * r.gain * r.share)
    end
    if r.want == 0 and r.gain == 0 then
      if r.voice then r.voice:stop() end
      running[name] = nil
    end
  end
end

return sound
