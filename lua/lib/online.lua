-- Wallpapers from the web, for the picker: local online = require "online".
--
--   online.search(source, text, colour)  look for text ("" for what's popular)
--                             on "wallhaven" or "steam"; the results come as
--                             online.list()
--   online.list()             { { path = "online:...", name, width, height, ... } }
--   online.more()             the next page
--   online.status()           "loading", "ready" or "error", and why
--   online.files(path)        the files a result is seen by: the picture itself
--                             once online.want(path) got it, and its preview
--   online.want(path)         get the picture itself, to see it large
--   online.fetch(path, f)     into the first wallpaper folder; f(file) or f(nil, why)
--   online.note()             what a fetch is doing, as text, or nil
--
-- Wallhaven is asked through its API, which needs no key: pictures safe for
-- work, 1920 x 1080 or larger. Steam is asked for the videos of Wallpaper
-- Engine's Workshop, from the page a browser would show: its answer is in it as
-- JSON, and reading it needs no key either. Those rated for adults are left out.
--
-- Steam hands a Workshop item only to an account that has Wallpaper Engine. The
-- Steam app downloads it, told to by its command line: it uses the account
-- that's logged in there, and starts if it isn't running. Without the app,
-- steamcmd does, when picker.conf's [online] steam_user names the account it's
-- logged in to. Either puts it in Steam's folder, which the library has in it
-- (gallery.c). With neither, its page is opened.
--
-- Everything is fetched by curl. Answers are kept for an hour and previews for
-- a week, in ~/.cache/callia-picker/online.

local conf = require "conf"
local json = require "json"

local online = {}

local app = "431960" -- Wallpaper Engine's.
local home = os.getenv("HOME") or ""
local function from(variable, rest)
  local base = os.getenv(variable)
  return base and base:sub(1, 1) == "/" and base or home .. rest
end
local cache = from("XDG_CACHE_HOME", "/.cache") .. "/callia-picker/online"

local function quote(s) return "'" .. tostring(s):gsub("'", "'\\''") .. "'" end
local function encode(s)
  return (s:gsub("[^%w%-_.~]", function(c) return string.format("%%%02X", c:byte()) end))
end
local curl = "curl -fsSL --proto =https --proto-redir =https --connect-timeout 15 --speed-limit 500 --speed-time 20 "

local function there(path)
  local file = io.open(path, "rb")
  if not file then return false end
  local size = file:seek("end")
  file:close()
  return (size or 0) > 0
end
local function read(path)
  local file = io.open(path, "rb")
  if not file then return nil end
  local text = file:read("a")
  file:close()
  return text
end

local items, by_path = state({}), {}
local phase, why = state("ready"), nil
local tick = state(0)  -- A preview or a picture came.
local note = state(nil)
local asked            -- { source, text, colour }
local page, last = 0, false
local serial = 0       -- Of the search: what an older one brings is dropped.

-- Whether a file is a video, by its name (as video.c has it).
local videos = { mp4 = true, webm = true, mkv = true, mov = true, m4v = true, avi = true, gif = true }
function online.plays(path) return videos[(path:match("%.(%w+)$") or ""):lower()] == true end

function online.is(path) return path ~= nil and path:sub(1, 7) == "online:" end
function online.list() return items.value end
function online.status() return phase.value, why end
function online.note() return note.value end
function online.item(path) return by_path[path] end

-- Sources: url(text, page, colour), and read(body): its items, and whether
-- that was the last page; or nil and why.

-- The nearest of the colours Wallhaven can look for to each of the picker's.
local palette = { red = "cc0000", orange = "ff6600", yellow = "ffcc33", green = "669900", teal = "66cccc",
                  blue = "0066cc", purple = "663399", pink = "ea4c88", grey = "999999" }

local sources = {}
sources.wallhaven = {
  label = "Wallhaven",
  url = function(text, number, colour)
    return "https://wallhaven.cc/api/v1/search?purity=100&atleast=1920x1080&page=" .. number
      .. (text ~= "" and "&sorting=relevance&q=" .. encode(text) or "&sorting=toplist&topRange=1M")
      .. (palette[colour] and "&colors=" .. palette[colour] or "")
  end,
  read = function(body)
    local answer, wrong = json.decode(body)
    if type(answer) ~= "table" or type(answer.data) ~= "table" then return nil, wrong or "no results in it" end
    local list = {}
    for _, d in ipairs(answer.data) do
      local id, url, thumb = d.id, d.path, d.thumbs and d.thumbs.original
      local name = type(url) == "string" and url:match("^https://w%.wallhaven%.cc/.*/(wallhaven%-%w+%.%a+)$")
      if type(id) == "string" and id:match("^%w+$") and name and type(thumb) == "string"
        and thumb:match("^https://th%.wallhaven%.cc/") then
        list[#list + 1] = { id = id, name = name, url = url, thumb = thumb, width = d.dimension_x,
                            height = d.dimension_y, bytes = d.file_size, page = "https://wallhaven.cc/w/" .. id }
      end
    end
    local meta = answer.meta or {}
    return list, (tonumber(meta.current_page) or 1) >= (tonumber(meta.last_page) or 1)
  end,
}

-- The results are in JSON kept as a string in JSON, more than once over: the
-- list of those with a publishedfileid, wherever it is.
local function workshop(value, depth)
  if depth > 24 then return nil end
  if type(value) == "string" then
    if not value:find("^%s*[%[{]") or not value:find("publishedfileid", 1, true) then return nil end
    return workshop(json.decode(value), depth + 1)
  end
  if type(value) ~= "table" then return nil end
  if type(value[1]) == "table" and value[1].publishedfileid and value[1].preview_url then return value end
  for _, inner in pairs(value) do
    local found = workshop(inner, depth + 1)
    if found then return found end
  end
end

local adult = { Mature = true, Questionable = true }
sources.steam = {
  label = "Steam Workshop",
  url = function(text, number)
    return "https://steamcommunity.com/workshop/browse/?appid=" .. app
      .. "&section=readytouseitems&requiredtags%5B%5D=Video&p=" .. number
      .. (text ~= "" and "&browsesort=textsearch&searchtext=" .. encode(text) or "&browsesort=trend&days=30")
  end,
  read = function(body)
    local data = body:match('<script type="application/json"[^>]*id="valve%-ssr%-data"[^>]*>(.-)</script>')
    if not data then return nil, "Steam's page isn't what it was" end
    local found = workshop(data, 0)
    if not found then return {}, true end
    local list = {}
    for _, d in ipairs(found) do
      local id, title, thumb = tostring(d.publishedfileid), d.title, d.preview_url
      local ok, video = id:match("^%d+$") and type(title) == "string" and type(thumb) == "string"
        and thumb:match("^https://[%w.]+%.steamusercontent%.com/") and not d.banned, false
      local width, height
      for _, t in ipairs(type(d.tags) == "table" and d.tags or {}) do
        local tag = tostring(t.tag)
        if adult[tag] then ok = false end
        if tag == "Video" then video = true end
        local w, h = tag:match("^(%d+) x (%d+)$")
        if w then width, height = tonumber(w), tonumber(h) end
      end
      if ok and video then
        list[#list + 1] = {
          id = id, name = title:gsub("%s+", " "), video = true, bytes = tonumber(d.file_size),
          -- As a JPEG: some are animated GIFs of several MB.
          thumb = thumb:match("^[^?]*") .. "?imw=1024&imh=1024&ima=fit&impolicy=Letterbox&output-format=jpeg",
          video_width = width, video_height = height,
          page = "https://steamcommunity.com/sharedfiles/filedetails/?id=" .. id,
        }
      end
    end
    return list, #found == 0
  end,
}
online.sources = sources

-- Previews: ten at a time, the first ones first, each shown as it comes. A GIF
-- gets a name that says so: it's then seen by a frame a second in, as the first
-- is often black.
local function previews(list)
  local mine, missing, words = serial, {}, {}
  for _, item in ipairs(list) do
    if there(item.preview) then
      item.seen = true
      if there(item.preview .. ".gif") then item.preview = item.preview .. ".gif" end
    else
      missing[#missing + 1] = item
      words[#words + 1] = quote(item.preview) .. " " .. quote(item.thumb)
    end
  end
  if #missing == 0 then return end
  local function check()
    local came = false
    for _, item in ipairs(missing) do
      if not item.seen and there(item.preview) then
        item.seen, came = true, true
        if there(item.preview .. ".gif") then item.preview = item.preview .. ".gif" end
      end
    end
    if came and mine == serial then tick.value = tick.value + 1 end
  end
  local timer = callia.every(0.25, check)
  exec.run("printf '%s\\0' " .. table.concat(words, " ") .. " | xargs -0 -n 2 -P 10 sh -c '" .. curl:gsub("%s+$", "")
           .. " --max-time 60 -o \"$0.part\" \"$1\" 2>/dev/null && { [ \"$(head -c 3 \"$0.part\")\" != GIF ] || ln -sf \"$0\" \"$0.gif\"; } && mv -f \"$0.part\" \"$0\"'", function()
    timer:stop()
    check()
  end)
end

local function hash(text)
  local h = 5381
  for k = 1, #text do h = (h * 33 + text:byte(k)) & 0xffffffffffff end
  return string.format("%012x", h)
end

local function failed(reason)
  why = reason
  phase.value = "error"
  callia.log("online: " .. reason)
end

local function load_page()
  local source, mine, number = sources[asked.source], serial, page + 1
  local url = source.url(asked.text, number, asked.colour)
  local file = cache .. "/" .. asked.source .. "-" .. hash(url) .. ".answer"
  phase.value = "loading"
  -- An answer under an hour old is used again.
  local f = quote(file)
  exec.run("mkdir -p " .. quote(cache) .. " && { [ -n \"$(find " .. f .. " -mmin -60 2>/dev/null)\" ] || { "
           .. curl .. "--compressed --max-time 40 -o " .. f .. ".part " .. quote(url) .. " 2>/dev/null && mv -f " .. f .. ".part " .. f
           .. "; }; }", function(_, status)
    if mine ~= serial then return end
    if status ~= 0 then
      return failed(status == 127 and "Searching needs curl, which isn't installed"
                    or status == 22 and source.label .. " refused: too many searches, maybe. Try again in a minute"
                    or "Can't reach " .. source.label)
    end
    local found, over = source.read(read(file) or "")
    if not found then
      os.remove(file)
      return failed("Can't read " .. source.label .. "'s answer (" .. tostring(over) .. ")")
    end
    page, last = number, over
    local list, fresh = {}, {}
    for _, item in ipairs(items.value) do list[#list + 1] = item end
    for _, item in ipairs(found) do
      item.source, item.path = asked.source, "online:" .. asked.source .. ":" .. item.id
      item.preview = cache .. "/" .. asked.source .. "-" .. item.id .. ".preview"
      if not by_path[item.path] then
        by_path[item.path] = item
        list[#list + 1], fresh[#fresh + 1] = item, item
      end
    end
    previews(fresh)
    items.value = list
    phase.value = "ready"
    -- A page of nothing new, all of it left out: on to the next, not forever.
    if #fresh == 0 and not last and number < 8 then load_page() end
  end)
end

local pruned = false
function online.search(source, text, colour)
  if not pruned then
    pruned = true
    exec.run("find " .. quote(cache) .. " -maxdepth 1 ! -type d -mtime +7 -delete 2>/dev/null")
    online.look()
  end
  serial = serial + 1
  asked, page, last = { source = source, text = text, colour = colour }, 0, false
  by_path = {}
  why = nil
  items.value = {}
  load_page()
end

function online.stop()
  serial = serial + 1
  asked, by_path = nil, {}
  items.value = {}
  phase.value = "ready"
end

function online.more()
  if asked and not last and phase.value == "ready" then load_page() end
end
function online.has_more() return asked ~= nil and not last end

-- The pictures

function online.files(path)
  local _ = tick.value
  local item = by_path[path]
  if not item then return nil end
  return item.full, item.seen and item.preview or nil
end

-- Its size: a video's preview is a picture of another shape than the video.
function online.size(item)
  local _ = tick.value
  if item.width then return item.width, item.height end
  if not item.seen then return nil end
  local i = wallpaper.info(item.preview)
  item.width, item.height = i and i.width, i and i.height
  local file = not item.width and io.open(item.preview, "rb")
  if file then
    local head = file:read(10) or ""
    file:close()
    if head:sub(1, 3) == "GIF" and #head == 10 then item.width, item.height = string.unpack("<I2I2", head, 7) end
  end
  return item.width, item.height
end

local getting = {}
function online.want(path)
  local item = by_path[path]
  if not item or item.video or item.full or getting[path] or (item.bytes or 0) > 30e6 then return end
  local file = cache .. "/" .. item.name
  if there(file) then
    item.full = file
    tick.value = tick.value + 1
    return
  end
  getting[path] = true
  local part = quote(file .. ".part")
  exec.run(curl .. "-o " .. part .. " " .. quote(item.url) .. " 2>/dev/null && mv -f " .. part .. " " .. quote(file),
           function(_, status)
    getting[path] = nil
    if status ~= 0 then return end
    item.full = file
    tick.value = tick.value + 1
  end)
end

-- Into the library

function online.folder()
  local first = conf.get("browser", "directories", "~/Pictures/Wallpapers"):match("^%s*([^,]-)%s*,")
    or conf.get("browser", "directories", "~/Pictures/Wallpapers"):match("^%s*(.-)%s*$")
  if first == "" then first = "~/Pictures/Wallpapers" end
  return (first:gsub("^~", function() return home end):gsub("(.)/+$", "%1"))
end

-- Whether a file is an item's: by its name, or a Workshop item's folder.
local function is_of(item, path, name)
  return item.video and path:find("/content/" .. app .. "/" .. item.id .. "/", 1, true) ~= nil
    or not item.video and name == item.name
end
-- Whether it's the wallpaper now: the shared one, or what the picker says is
-- the one it's choosing for.
function online.shown() return wallpaper.path end
function online.current(item)
  local path = online.shown()
  return path ~= nil and is_of(item, path, path:match("[^/]*$"))
end
-- The one in the library already, or just set.
function online.owned(item)
  if online.current(item) then return online.shown() end
  for _, w in ipairs(wallpaper.list()) do
    if is_of(item, w.path, w.name) then return w.path end
  end
end

local steam, steamcmd = state(false), state(false)
function online.look()
  exec.run("command -v steam >/dev/null", function(_, status) steam.value = status == 0 end)
  exec.run("command -v steamcmd >/dev/null", function(_, status) steamcmd.value = status == 0 end)
end

local function steam_user()
  local user = conf.get("online", "steam_user", "")
  return user:match("^[%w_.@-]+$") and user:sub(1, 1) ~= "-" and user or nil
end

-- What choosing it does: "have", "download" or "page" (its page opens).
function online.way(item)
  if online.owned(item) then return "have" end
  if not item.video or steam.value or (steamcmd.value and steam_user()) then return "download" end
  return "page"
end

local busy = false
function online.busy() return busy end

-- Copied to a hidden name first, so the library never has half a file.
local function copied(file, name, done)
  local folder = online.folder()
  local to, part = folder .. "/" .. name, quote(folder .. "/." .. name .. ".part")
  exec.run("mkdir -p " .. quote(folder) .. " && cp --reflink=auto -- " .. quote(file) .. " " .. part .. " && mv -f -- " .. part .. " "
           .. quote(to) .. " || { rm -f -- " .. part .. "; exit 1; }", function(_, status)
    if status ~= 0 then return done(nil, "Can't write to " .. folder) end
    wallpaper.rescan()
    done(to)
  end)
end

local function percent(file, bytes, label)
  return callia.every(0.25, function()
    local i = wallpaper.info(file)
    if i and bytes and bytes > 0 then
      note.value = label .. " " .. math.min(99, math.floor(i.bytes / bytes * 100)) .. "%"
    end
  end)
end

-- Tells the Steam app to download $2 of $1, and waits: how it went is in its
-- log, and how far it is in what's on the disk (the files have their whole size
-- from the start). Progress goes to the file $3. Prints Steam's word for the
-- outcome, then the item's folder.
local steam_script = [=[
root="$HOME/.local/share/Steam"; log="$root/logs/workshop_log.txt"
from=$(wc -c 2>/dev/null <"$log" || echo 0)
setsid steam -silent +workshop_download_item "$1" "$2" </dev/null >/dev/null 2>&1 &
places() { { echo "$root"; sed -n 's/.*"path"[^"]*"\(.*\)".*/\1/p' "$root/steamapps/libraryfolders.vdf" 2>/dev/null; } | sort -u; }
still=0; before=
while [ $still -lt 240 ]; do
  sleep 0.5
  [ "$(wc -c 2>/dev/null <"$log" || echo 0)" -ge "$from" ] || from=0
  said=$(tail -c +$((from + 1)) "$log" 2>/dev/null | sed -n "s/.*Download item $2 result : *//p" | tail -n 1)
  if [ -n "$said" ]; then
    echo "$said"
    places | while IFS= read -r place; do
      [ -f "$place/steamapps/workshop/content/$1/$2/project.json" ] && echo "$place/steamapps/workshop/content/$1/$2"
    done | head -n 1
    exit 0
  fi
  now=$(places | while IFS= read -r place; do du -skx "$place/steamapps/workshop/downloads/$1/$2" 2>/dev/null; done | cut -f 1 | head -n 1)
  echo "$now" >"$3"
  if [ "$now" = "$before" ]; then still=$((still + 1)); else still=0; before=$now; fi
done
exit 1
]=]

local function steam_app(item, done)
  local progress = cache .. "/steam-" .. item.id .. ".progress"
  os.remove(progress)
  note.value = "Asking Steam for it"
  local timer = callia.every(0.25, function()
    local kib = tonumber(read(progress) or "")
    if kib and kib > 0 and item.bytes and item.bytes > 0 then
      note.value = "Downloading " .. math.min(99, math.floor(kib * 1024 / item.bytes * 100)) .. "%"
    end
  end)
  exec.run("sh -c " .. quote(steam_script) .. " sh " .. app .. " " .. item.id .. " " .. quote(progress), function(output, status)
    timer:stop()
    os.remove(progress)
    local said, folder = output:match("^([^\n]*)\n?([^\n]*)")
    if status ~= 0 then return done(nil, "Steam didn't answer: is it logged in?") end
    if not said:find("^OK") then
      callia.log("Steam, for " .. item.id .. ": " .. said)
      return done(nil, said:find("Denied") and "Steam refused: the account needs Wallpaper Engine" or "Steam says: " .. said)
    end
    local project = folder ~= "" and json.decode(read(folder .. "/project.json") or "")
    local file = type(project) == "table" and project.file
    if type(file) ~= "string" or file:find("..", 1, true) or not online.plays(file) or not there(folder .. "/" .. file) then
      return done(nil, "What Steam downloaded isn't a video")
    end
    wallpaper.rescan()
    done(folder .. "/" .. file)
  end)
end

local function steam_fetch(item, done)
  if steam.value then return steam_app(item, done) end
  local user = steamcmd.value and steam_user()
  if not user then
    exec.run("xdg-open " .. quote(item.page) .. " >/dev/null 2>&1")
    return done(nil, "Downloading it takes Steam, which isn't installed")
  end
  note.value = "Downloading with steamcmd, " .. (item.bytes and math.ceil(item.bytes / 1e6) .. " MB" or "a moment")
  exec.run("steamcmd +@ShutdownOnFailedCommand 1 +@NoPromptForPassword 1 +login " .. quote(user)
           .. " +workshop_download_item " .. app .. " " .. item.id .. " +quit 2>&1 | tail -c 8000", function(output)
    wallpaper.rescan()
    local file = online.owned(item)
    if file then return done(file) end
    callia.log("steamcmd: " .. output)
    if output:find("[Pp]assword") or output:find("Login Failure") or output:find("Not logged on") then
      return done(nil, "Log in once in a terminal first: steamcmd +login " .. user)
    end
    done(nil, "Steam didn't give it: the account needs Wallpaper Engine")
  end)
end

function online.fetch(path, f)
  local item = by_path[path]
  if not item or busy then return end
  local mine = online.owned(item)
  if mine then return f(mine) end
  busy = true
  local timer
  local function done(file, reason)
    if timer then timer:stop() end
    busy = false
    note.value = reason
    f(file, reason)
  end
  if item.video then return steam_fetch(item, done) end
  if item.full then return copied(item.full, item.name, done) end
  note.value = "Downloading"
  local file = cache .. "/" .. item.name .. ".get" -- Not online.want's, which may be at it too.
  timer = percent(file, item.bytes, "Downloading")
  exec.run(curl .. "-o " .. quote(file) .. " " .. quote(item.url) .. " 2>/dev/null", function(_, status)
    if status ~= 0 then
      os.remove(file)
      return done(nil, "The download didn't finish")
    end
    copied(file, item.name, function(...)
      os.remove(file)
      done(...)
    end)
  end)
end

function online.clear_note() if not busy then note.value = nil end end

return online
