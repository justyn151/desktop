-- The sidebar's places, in the C files' order: home and the usual folders
-- in it that exist, the whole filesystem and the trash; then the
-- bookmarks (GTK's file, shared with GTK's dialogs and other file
-- managers); then the drives mounted where removable ones go. Read in a
-- binding, it follows the bookmarks file, user-dirs.dirs and the mounts.
--
--   places.list()              { { heading = "Places" }, { name, path, icon, hue, drive }, ... }
--   places.trash               the trash's files folder
--   places.bookmarked(path)    whether it's a bookmark
--   places.bookmark(path, on)  add it to the bookmarks (at the end) or take it out; nil and why when the
--                              file can't be written

local fs = require "fs"

local places = {}

local home = fs.home()
local config_home = os.getenv("XDG_CONFIG_HOME")
if not config_home or config_home:sub(1, 1) ~= "/" then config_home = home .. "/.config" end
local data_home = os.getenv("XDG_DATA_HOME")
if not data_home or data_home:sub(1, 1) ~= "/" then data_home = home .. "/.local/share" end

places.trash = data_home .. "/Trash/files"
local bookmarks_path = config_home .. "/gtk-3.0/bookmarks"
local user_dirs_path = config_home .. "/user-dirs.dirs"

local function is_dir(path)
  local s = fs.stat(path)
  return s and s.dir
end

local function decode(uri)
  local path = uri:match("^file://localhost(/.*)$") or uri:match("^file://(/.*)$")
  if not path then return nil end
  return (path:gsub("%%(%x%x)", function(h) return string.char(tonumber(h, 16)) end))
end

-- file:// and the path with what GLib escapes escaped, as GTK writes it.
function places.uri(path)
  return "file://" .. path:gsub("[^%w!$&'()*+,%-./:=@_~]", function(c) return string.format("%%%02X", c:byte()) end)
end

local folders = {
  { "DESKTOP", "Desktop", "desktop_windows", "secondary" },
  { "DOCUMENTS", "Documents", "description", "amber" },
  { "DOWNLOAD", "Downloads", "download", "blue" },
  { "MUSIC", "Music", "music_note", "rose" },
  { "PICTURES", "Pictures", "image", "tertiary" },
  { "VIDEOS", "Videos", "movie", "violet" },
}

local user_dirs = files.read(user_dirs_path)
local bookmarks = files.read(bookmarks_path)

function places.list()
  local list = { { heading = "Places" } }
  local text = user_dirs.value or ""
  if is_dir(home) then
    list[#list + 1] = { name = "Home", path = home, icon = "home", hue = "primary" }
    for _, f in ipairs(folders) do
      local value = text:match("XDG_" .. f[1] .. "_DIR=\"([^\"]*)\"")
      local path
      if value then
        path = value:gsub("^%$HOME", home)
        if path:sub(1, 1) ~= "/" then path = nil end
      end
      path = fs.normal(path or (home .. "/" .. f[2]))
      if path and path ~= home and is_dir(path) then
        list[#list + 1] = { name = path:match("([^/]+)$"), path = path, icon = f[3], hue = f[4] }
      end
    end
  end
  list[#list + 1] = { name = "File system", path = "/", icon = "hard_drive", hue = "secondary" }
  if is_dir(places.trash) then
    list[#list + 1] = { name = "Trash", path = places.trash, icon = "delete", hue = "secondary" }
  end
  local marked = false
  for line in (bookmarks.value or ""):gmatch("[^\r\n]+") do
    local uri, label = line:match("^(%S+)%s?(.*)$")
    local path = uri and decode(uri)
    if path and is_dir(path) then
      if not marked then list[#list + 1] = { heading = "Bookmarks" } marked = true end
      list[#list + 1] = { name = label ~= "" and label or (path == "/" and "/" or path:match("([^/]+)$")), path = path,
                          icon = "bookmark", hue = "primary", bookmark = true }
    end
  end
  local mounts = fs.mounts()
  if #mounts > 0 then
    list[#list + 1] = { heading = "Drives" }
    for _, m in ipairs(mounts) do
      list[#list + 1] = { name = m.name, path = m.path, icon = m.path:match("^/mnt/") and "hard_drive" or "usb",
                          hue = "teal", drive = m }
    end
  end
  return list
end

-- The bookmarks file's lines, as they are (a label after a space kept).
local function lines()
  local out = {}
  for line in (bookmarks.value or ""):gmatch("[^\r\n]+") do out[#out + 1] = line end
  return out
end

local function line_path(line)
  local uri = line:match("^(%S+)")
  return uri and decode(uri)
end

function places.bookmarked(path)
  for _, line in ipairs(lines()) do if line_path(line) == path then return true end end
  return false
end

-- Written to a file beside it and renamed over it, so a reader never sees
-- half; the gtk-3.0 folder made when it isn't there.
function places.bookmark(path, on)
  local kept = {}
  for _, line in ipairs(lines()) do
    if line_path(line) ~= path then kept[#kept + 1] = line end
  end
  if on then kept[#kept + 1] = places.uri(path) end
  local folder = bookmarks_path:match("^(.*)/[^/]+$")
  if not is_dir(folder) then
    local made, why = fs.make(fs.parent(folder), folder:match("([^/]+)$"), "folder")
    if not made then return nil, why end
  end
  local temp = bookmarks_path .. ".callia-" .. tostring(os.time())
  local file, why = io.open(temp, "w")
  if not file then return nil, why end
  file:write(table.concat(kept, "\n"), #kept > 0 and "\n" or "")
  file:close()
  local ok, err = os.rename(temp, bookmarks_path)
  if not ok then os.remove(temp) return nil, err end
  return true
end

return places
