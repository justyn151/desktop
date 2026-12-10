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

---@class fs
local fs = {}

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

---Open in the default application.
---@param path string
---@return true|nil ok, string? why
function fs.open(path) end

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

return fs
