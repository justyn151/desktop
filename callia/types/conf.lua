---@meta conf
-- callia's shipped `conf` module (lib/conf.lua), for lua-language-server.
-- Written by callia on every start: edits here are lost.

---@class conf
local conf = {}

---A value from callia.conf, as default's type; default when missing or not one.
---@generic T: boolean|number|string
---@param section string
---@param key string
---@param default T
---@return T
function conf.get(section, key, default) end

---Any ini text as { section = { key = "value" } }.
---@param text string?
---@return table<string, table<string, string>>
function conf.parse(text) end

---A value from what conf.parse returned, as default's type.
---@generic T: boolean|number|string
---@param parsed table<string, table<string, string>>
---@param section string
---@param key string
---@param default T
---@return T
function conf.value(parsed, section, key, default) end

---Change one value in a file, keeping the rest and its comments; nil takes the key out.
---@param path string
---@param section string
---@param key string
---@param value boolean|number|string|nil
---@return boolean ok, string? why
function conf.set(path, section, key, value) end

return conf
