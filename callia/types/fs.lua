---@meta fs
-- callia's `fs` module (modules/fs.c), for lua-language-server: apps only.
-- Written by callia on every start: edits here are lost.

---@class fs.Entry
---@field name string
---@field size integer Bytes; a link's target's
---@field mtime number Seconds since 1970
---@field mode integer st_mode
---@field dir? true
---@field link? true
---@field broken? true A link to nothing
---@field hidden? true Its name starts with a dot
---@field exec? true A file anyone may run

---@class fs.Listing
---@field path string
---@field error? string Why it can't be read
---@field generation integer
---@field entries fs.Entry[] Folders first, then naturally by name

---@class fs.Size
---@field bytes integer
---@field files integer
---@field folders integer

---@class fs.Mount
---@field path string
---@field name string
---@field device string
---@field type string

---@class fs.Stat
---@field dir? true
---@field link? true
---@field broken? true
---@field exec? true
---@field target? string A link's
---@field size integer
---@field mode integer
---@field mtime number
---@field atime number
---@field ctime number
---@field owner string|integer The uid when it has no name
---@field group string|integer

---@class fs.App
---@field id string
---@field name string

---@class fs
local fs = {}

---An image's thumbnail, an Image name; nil while it's made, false when it can't be.
---@param path string
---@param size integer At least this across
---@param mtime number The file's, from the listing
---@return string|false|nil
function fs.thumbnail(path, size, mtime) end

---A folder's size, counted on a worker; nil while it's counted.
---@param path string
---@return fs.Size?
function fs.size(path) end

---The mounted drives under /run/media, /media and /mnt.
---@return fs.Mount[]
function fs.mounts() end

---@param path string
---@return { total: integer, free: integer }?
function fs.usage(path) end

---@param path string
---@return fs.Stat|nil, string? why
function fs.stat(path) end

---Make a folder or a file, numbered ("name 2") rather than over one there.
---@param folder string
---@param name string
---@param kind "folder"|"file"
---@return string|nil name, string? why
function fs.make(folder, name, kind) end

---The applications that open its type, the default first.
---@param path string
---@return fs.App[]
function fs.apps(path) end

---A number that changes when the folder is read again; nil while first read.
---@param path string
---@return integer?
function fs.generation(path) end

---The folder's entries; nil while it's read.
---@param path string
---@return fs.Listing?
function fs.list(path) end

---Natural order: "file2" before "file10".
---@param a string
---@param b string
---@return boolean
function fs.less(a, b) end

---Every application to choose from, by name.
---@return fs.App[]
function fs.all_apps() end

---id opens files of path's type from now on (mimeapps.list).
---@param path string
---@param id string
---@return true|nil ok, string? why
function fs.set_default(path, id) end

---Start an executable in its folder; a script in the terminal.
---@param path string
---@return true|nil ok, string? why
function fs.run(path) end

---Open in the default application, or id's.
---@param path string
---@param id? string
---@return true|nil ok, string? why
function fs.open(path, id) end

---@param path string
---@return string
function fs.mime(path) end

---@return string
function fs.home() end

---@param path string
---@return string
function fs.parent(path) end

---~ expanded, . and .. and doubled slashes taken out; nil when not absolute.
---@param path string
---@return string?
function fs.normal(path) end

---Whether what's in it may change: home, the trash, files.conf's [safety] writable, or root.
---@param folder string
---@return boolean
function fs.writable(folder) end

---@class fs.Asking
---@field source string
---@field target string What's there with its name
---@field folders? true Both folders: replace merges
---@field several? true

---@class fs.Job
---@field id integer
---@field kind "copy"|"move"|"delete"
---@field count integer
---@field name string The first's
---@field destination? string
---@field current? string What it's on
---@field bytes integer
---@field total_bytes integer
---@field items integer
---@field total_items integer
---@field counted? true
---@field running? true
---@field paused? true
---@field cancelled? true
---@field asking? fs.Asking

---@class fs.Move
---@field from string
---@field to string

---@class fs.Finished
---@field id integer
---@field kind "copy"|"move"|"delete"
---@field destination? string
---@field trash? true
---@field made fs.Move[]
---@field failed integer
---@field failed_name? string
---@field why? string
---@field skipped integer
---@field merged integer
---@field cancelled? true

---@class fs.Failure
---@field path string
---@field why string
---@field code? "protected"|"drive"|"exists"

---A job: its id, or nil and why.
---@param paths string[]
---@param folder string
---@return integer|nil id, string? why
function fs.copy(paths, folder) end

---@param paths string[]
---@param folder string
---@return integer|nil id, string? why
function fs.move(paths, folder) end

---For good; from the trash, their info goes too.
---@param paths string[]
---@return integer|nil id, string? why
function fs.delete(paths) end

---@return integer|nil id, string? why
function fs.empty_trash() end

---Those not finished, the running one first.
---@return fs.Job[]
function fs.jobs() end

---@param id integer
---@param paused boolean
---@return boolean
function fs.pause(id, paused) end

---@param id integer
---@return boolean
function fs.cancel(id) end

---@param id integer
---@param answer "skip"|"both"|"replace"|"cancel"
---@param all? boolean
---@return boolean asked
function fs.answer(id, answer, all) end

---Grows as jobs finish: for callia.on_change.
---@return integer
function fs.finished() end

---@return fs.Finished[]
function fs.take_finished() end

---@param paths string[]
---@return fs.Move[] moved, fs.Failure[] failed
function fs.trash(paths) end

---@param paths string[]
---@return fs.Move[] restored, fs.Failure[] failed
function fs.restore(paths) end

---@return string?
function fs.trash_folder() end

---Where something in the trash came from.
---@param path string
---@return string?
function fs.origin(path) end

---Never over something.
---@param from string
---@param to string
---@return true|nil ok, string? why, string? code
function fs.rename(from, to) end

---An empty folder or file goes.
---@param path string
---@return true|nil ok, string? why, string? code
function fs.unmake(path) end

return fs
