-- How files and folders are drawn, for files and for the shell (the
-- desktop's icons, the launcher's file results, the dock's folders):
-- local fileart = require "fileart".
--
--   fileart.kind(entry)          "folder", "image", "code", ... from the name
--   fileart.info(entry)          { kind, icon, hue, label }
--   fileart.folder { size, hue, icon, open, sheets, dim, id }
--                                a folder: its back, sheets peeking out, the
--                                front in the hue's container with its icon;
--                                open (hovered) lifts the sheets, "drop" more
--   fileart.file { size, hue, icon, radius, id }
--                                a file's tile: its kind's symbol in its hue
--   fileart.icon { entry, size, open, selected, id }
--                                whichever of the two the entry is
--
-- An entry is fs.list's: { name, dir, link, exec, ... }. Hues are
-- style.hue's names. The kinds each get their own drawing later; until then
-- a file is its symbol on a tile.

local fileart = {}

local kinds = {
  folder = { "folder", "primary", "Folder" },
  image = { "image", "tertiary", "Image" },
  video = { "movie", "violet", "Video" },
  audio = { "music_note", "rose", "Audio" },
  pdf = { "picture_as_pdf", "rose", "PDF document" },
  doc = { "description", "blue", "Document" },
  sheet = { "table_chart", "green", "Spreadsheet" },
  slides = { "slideshow", "amber", "Presentation" },
  code = { "code", "secondary", "Source code" },
  archive = { "folder_zip", "amber", "Archive" },
  app = { "deployed_code", "blue", "Application" },
  text = { "article", "secondary", "Text" },
  design = { "design_services", "violet", "Design" },
  iso = { "album", "secondary", "Disk image" },
  markdown = { "markdown", "secondary", "Markdown" },
  font = { "font_download", "amber", "Font" },
  model = { "view_in_ar", "blue", "3D model" },
  ebook = { "menu_book", "rose", "E-book" },
  calendar = { "event", "rose", "Calendar" },
  contact = { "contact_page", "blue", "Contact" },
  database = { "database", "tertiary", "Database" },
  log = { "receipt_long", "secondary", "Log" },
  key = { "key", "violet", "Key" },
  subtitle = { "closed_caption", "amber", "Subtitles" },
  vector = { "draw", "violet", "Vector image" },
  rom = { "videogame_asset", "violet", "Game ROM" },
  program = { "terminal", "teal", "Program" },
  link = { "link_off", "secondary", "Broken link" },
  file = { "draft", "secondary", "File" },
}

local by_extension = {}
for kind, list in pairs {
  image = "png jpg jpeg gif webp bmp tif tiff heic heif avif jxl ico raw cr2 nef arw dng psd xcf kra",
  video = "mp4 mkv webm mov avi m4v wmv flv mpg mpeg ts 3gp ogv",
  audio = "mp3 flac ogg opus wav m4a aac wma aiff alac mid midi",
  pdf = "pdf",
  doc = "doc docx odt rtf pages wpd",
  sheet = "xls xlsx ods csv tsv numbers",
  slides = "ppt pptx odp key",
  code = "c h cc cpp cxx hpp hh rs go py rb js mjs cjs ts tsx jsx lua java kt kts swift cs php pl sh bash zsh fish " ..
    "zig nim hs ml scala dart r jl ex exs erl clj vue svelte html htm css scss sass less qml json yaml yml toml xml " ..
    "ini conf cfg mk cmake gradle sql vim el diff patch",
  archive = "zip tar gz tgz bz2 tbz xz txz zst tzst 7z rar lz lz4 lzma cab deb rpm pkg",
  app = "appimage flatpakref desktop apk exe msi",
  text = "txt text nfo me",
  design = "fig sketch xd ai indd blend",
  iso = "iso img dmg vhd vhdx qcow2 vdi vmdk",
  markdown = "md markdown mdx rst org adoc",
  font = "ttf otf woff woff2 pcf bdf",
  model = "obj stl fbx gltf glb 3mf ply dae usd usdz",
  ebook = "epub mobi azw azw3 fb2 djvu cbz cbr",
  calendar = "ics ical vcs",
  contact = "vcf vcard",
  database = "db sqlite sqlite3 mdb accdb",
  log = "log",
  key = "pem crt cer key pub gpg asc p12 pfx der csr",
  subtitle = "srt ass ssa vtt sub",
  vector = "svg svgz eps",
  rom = "nes sfc smc gb gbc gba nds n64 z64 v64 nsp xci gcm rvz wbfs cso chd",
} do
  for extension in list:gmatch("%S+") do by_extension[extension] = kind end
end

-- Folders known by name, with their own symbol and hue.
local special = {
  Desktop = { "desktop_windows", "secondary" }, Documents = { "description", "amber" },
  Downloads = { "download", "blue" }, Pictures = { "image", "tertiary" }, Music = { "music_note", "rose" },
  Videos = { "movie", "violet" }, Projects = { "code_blocks", "secondary" }, Templates = { "draft", "teal" },
  Public = { "folder_shared", "green" }, Screenshots = { "screenshot_monitor", "secondary" },
  Games = { "sports_esports", "violet" }, Wallpapers = { "wallpaper", "violet" },
}

function fileart.kind(entry)
  if entry.dir then return "folder" end
  if entry.broken then return "link" end
  local name = entry.name or ""
  local extension = name:match("%.([^.]+)$")
  local kind = extension and by_extension[extension:lower()]
  if kind then return kind end
  local lower = name:lower()
  if lower == "makefile" or lower == "dockerfile" or lower == "pkgbuild" or lower == "cmakelists.txt" then
    return "code"
  end
  if lower:match("^readme") or lower:match("^license") or lower:match("^copying") then return "text" end
  if entry.exec then return "program" end
  return "file"
end

function fileart.info(entry)
  local kind = fileart.kind(entry)
  local k = kinds[kind]
  local icon, hue = k[1], k[2]
  if kind == "folder" then
    local s = special[entry.name]
    if s then icon, hue = s[1], s[2] end
  end
  return { kind = kind, icon = icon, hue = hue, label = k[3] }
end

-- A folder, size wide and 4/5 of that high: the back in a darker shade with
-- its tab, up to two sheets peeking out of it, the front in the hue's
-- container with the symbol. open = true lifts the sheets a little, one
-- after the other; open = "drop" lifts them more, for something dragged
-- over it.
function fileart.folder(t)
  local w = t.size or 48
  local h = math.floor(w * 0.8 + 0.5)
  local hue = style.hue(t.hue or "primary")
  local front, ink = hue.container, hue.on_container
  if t.dim then
    front = callia.mix(front, style.container_low, 0.45)
    ink = callia.mix(ink, style.container_low, 0.45)
  end
  local back = callia.mix(front, "#000000", 0.32)
  local r = math.max(2, math.floor(w * 0.085 + 0.5))
  local lift = t.open == "drop" and 0.14 or t.open and 0.09 or 0
  local sheet_w, sheet_h = math.floor(w * 0.42 + 0.5), math.floor(h * 0.52 + 0.5)
  local front_w, front_h = math.floor(w * 0.834 + 0.5), math.floor(h * 0.648 + 0.5)
  local function sheet(x, color, delay)
    return Box {
      width = sheet_w, height = sheet_h, radius = math.max(2, math.floor(r * 0.6 + 0.5)), background = color,
      translate_x = x, translate_y = math.floor(h * 0.18 - sheet_h * lift + 0.5),
      animate = { translate_y = spring { stiffness = 380, damping = 31, delay = delay } },
    }
  end
  local layers = {
    width = w, height = h, align = "start", id = t.id,
    -- The back and its tab.
    Box { width = math.floor(w * 0.4 + 0.5), height = math.floor(h * 0.24 + 0.5), radius = r, background = back,
          translate_x = math.floor(w * 0.06 + 0.5) },
    Box { width = w, height = h - math.floor(h * 0.1 + 0.5), radius = r, background = back,
          translate_y = math.floor(h * 0.1 + 0.5) },
  }
  if t.sheets ~= false then
    layers[#layers + 1] = sheet(math.floor(w * 0.18 + 0.5), callia.mix(ink, front, 0.88), 0)
    layers[#layers + 1] = sheet(math.floor(w * 0.42 + 0.5), callia.mix(ink, front, 0.70), 0.04)
  end
  local glyph = math.floor(front_h * 0.55 + 0.5)
  layers[#layers + 1] = Box {
    width = front_w, height = front_h, radius = r, background = front,
    translate_x = math.floor((w - front_w) / 2 + 0.5), translate_y = h - front_h,
    w >= 28 and Icon { t.icon or "folder", size = glyph, color = ink, fill = 1 } or nil,
  }
  return Stack(layers)
end

-- A file's tile: its kind's symbol on its hue's container, rounded by
-- radius (a quarter of its size by default).
function fileart.file(t)
  local w = t.size or 48
  local hue = style.hue(t.hue or "secondary")
  return Box {
    width = w, height = w, radius = t.radius or math.floor(w * 0.26 + 0.5), background = hue.container, id = t.id,
    animate = { radius = style.morph or nil },
    Icon { t.icon or "draft", size = math.floor(w * 0.52 + 0.5), color = hue.on_container, fill = 1 },
  }
end

-- The entry as a folder or a file's tile. selected rounds the tile into a
-- circle (the list's rows do this); folders keep their shape.
function fileart.icon(t)
  local info = t.info or fileart.info(t.entry)
  if info.kind == "folder" then
    return fileart.folder { size = t.size, hue = info.hue, icon = info.icon, open = t.open, id = t.id,
                            sheets = t.sheets }
  end
  local w = t.size or 48
  return fileart.file { size = w, hue = info.hue, icon = info.icon, id = t.id,
                        radius = t.selected and w / 2 or nil }
end

return fileart
