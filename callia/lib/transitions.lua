-- The wallpaper transitions, by name: local transitions = require "transitions".
-- lib/wallshow.lua plays them; Settings and the editor offer them.
--
-- Three families. The subject's (each starts from the new wallpaper's
-- subject, cut out by rembg, or the middle without it) are long and play
-- in phases; the simple ones use the two pictures alone and are short;
-- sand's turn the picture into grains that fly and land as the new one.
--
-- callia.conf's [wallpaper] transition is one of these names, a family
-- ("subject", "simple" or "sand": another of that family each time) or "random"
-- (another of any each time). [wallpaper] length is how long one plays:
-- "own" (the default: each its own, below) or seconds, the same for all.

local transitions = {}

-- { name, label, icon, seconds, what it does }
transitions.subject = {
  { "ink", "Ink", "water_drop", 2.6, "its lines sketched, then it floods in behind a rim of glass" },
  { "dust", "Dust", "grain", 2.8, "the subject flashes white, the picture gathers from grains" },
  { "sketch", "Sketch", "draw", 3.2, "the subject outlined, inked and painted, the old one folding away" },
  { "pencil", "Pencil", "edit", 2.8, "a sheet sweeps across: pencil on paper, then paint" },
  { "cutout", "Cutout", "content_cut", 2.6, "the subject traced and filled flat, a dark slab brings the rest" },
  { "lift", "Lift", "flip_to_front", 3.0, "the subject rises out first with its shadow, the rest grows in behind" },
  { "watercolour", "Watercolour", "brush", 3.2, "the old one washes to paper, the new one bleeds in from the subject" },
  { "focus", "Focus pull", "lens_blur", 2.8, "all goes soft; the subject comes into focus first, then the rest" },
  { "spotlight", "Spotlight", "highlight", 3.4, "the lights go down, a beam finds the subject, then the lights come up" },
  { "silhouette", "Silhouette", "wb_twilight", 3.0, "the subject black and backlit, colour fills it, the background dawns" },
  { "neon", "Neon", "emoji_objects", 3.2, "the subject's outline flickers on as neon, then everything lights up" },
  { "hologram", "Hologram", "view_in_ar", 3.0, "the subject projected in blue scan lines, then solid, then the rest" },
  { "halftone", "Halftone", "blur_on", 3.0, "printed in big comic dots, the subject first, the dots shrinking away" },
  { "glass", "Stained glass", "auto_awesome_mosaic", 3.2, "set in glass panes and lead, the subject's first, then light through" },
  { "shadow", "Shadow first", "dark_mode", 3.0, "the subject's shadow falls across first, then the subject, then the rest" },
}
transitions.simple = {
  { "fade", "Fade", "gradient", 0.8, "one into the other, drifting in a little" },
  { "wipe", "Wipe", "swipe_right", 1.0, "a slanted soft edge crosses from the left" },
  { "iris", "Iris", "radio_button_unchecked", 1.1, "a circle opens from the middle" },
  { "blinds", "Blinds", "view_week", 1.2, "upright slats turn over, left to right" },
  { "pixels", "Pixels", "grid_on", 0.9, "into ever larger squares and back out" },
  { "shatter", "Shatter", "broken_image", 1.4, "the old one cracks into cells that shrink away" },
  { "burn", "Burn", "local_fire_department", 1.3, "it burns away in patches with a glowing edge" },
  { "swirl", "Swirl", "cyclone", 1.2, "the old one twists away, the new one untwists" },
  { "zoom", "Zoom", "zoom_in", 0.9, "the old one rushes at you, the new one comes out of the blur" },
  { "glitch", "Glitch", "blur_on", 0.8, "bands jump with split colours until the new one holds" },
  { "tiles", "Tiles", "apps", 1.2, "square tiles flip over in no order" },
  { "ripple", "Ripple", "waves", 1.3, "a ring of waves spreads from the middle" },
  { "peel", "Peel", "flip", 1.6, "the old one peels off from a corner like a sticker" },
  { "origami", "Origami", "category", 2.0, "the old one folds in half, in half again, and flies off" },
}

transitions.sand = {
  { "vortex", "Vortex", "cyclone", 3.2, "the grains lift off into a turning ring and land as the new one" },
  { "globe", "Globe", "public", 3.4, "the picture wraps round a turning globe, then unwraps as the new one" },
  { "galaxy", "Galaxy", "blur_circular", 3.4, "a flat spinning disc, faster at its heart" },
  { "tornado", "Tornado", "tornado", 3.4, "a funnel, wide at the top, whirling faster low down" },
  { "bloom", "Bloom", "local_florist", 2.4, "the old one streams out in curved strands, the new one streams in" },
  { "drift", "Drift", "air", 2.4, "the old one blows away to the right, the new one in from the left" },
  { "hourglass", "Hourglass", "hourglass_top", 3.4, "the old one crumbles and pours down, the new one piles up from the bottom" },
  { "gather", "Gather", "scatter_plot", 3.2, "the old one blows away, grains spiral in and settle, the subject first" },
  { "shards", "Shards", "broken_image", 2.4, "the old one cracks from the subject and breaks away in tumbling glass" },
}

transitions.families = {
  { "random", "Any", "shuffle" },
  { "subject", "From the subject", "person" },
  { "simple", "Simple", "bolt" },
  { "sand", "Sand", "grain" },
}

-- name -> { name, label, icon, seconds, what, family }
transitions.by_name = {}
for _, family in ipairs { "subject", "simple", "sand" } do
  for _, t in ipairs(transitions[family]) do
    transitions.by_name[t[1]] = { name = t[1], label = t[2], icon = t[3], seconds = t[4], what = t[5], family = family }
  end
end

-- The family a [wallpaper] transition value belongs to: random, subject or simple.
function transitions.family(value)
  if value == "subject" or value == "simple" or value == "sand" then return value end
  local t = transitions.by_name[value]
  return t and t.family or "random"
end

-- The lengths Settings offers: { value, label }.
transitions.lengths = { { "own", "Its own" }, { "0.6", "0.6 s" }, { "1", "1 s" }, { "2", "2 s" },
                        { "3", "3 s" }, { "5", "5 s" } }

-- How long a transition plays for a [wallpaper] length value: its own, or
-- the seconds given (0.2 to 20).
function transitions.seconds(name, length)
  local given = tonumber(length)
  if given and given >= 0.2 and given <= 20 then return given end
  local t = transitions.by_name[name]
  return t and t.seconds or 2.6
end

-- A name to play for a value, not the same as last when there's a choice.
function transitions.pick(value, last)
  if transitions.by_name[value] then return value end
  local pool = {}
  for _, family in ipairs { "subject", "simple", "sand" } do
    if value == family or value == "random" or not value then
      for _, t in ipairs(transitions[family]) do pool[#pool + 1] = t[1] end
    end
  end
  if #pool == 0 then -- An unknown value: as random.
    return transitions.pick("random", last)
  end
  local pick
  repeat pick = pool[math.random(#pool)] until pick ~= last or #pool < 2
  return pick
end

return transitions
