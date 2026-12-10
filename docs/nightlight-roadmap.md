# Night light roadmap

Warmer colours in the evening: the screens' colour temperature lowered from sunset to sunrise (or between two set times), eased in over half an hour. Split out of the hardening roadmap (step 1, "Missing outright") on 2026-12-10: it needs a gamma client and a schedule, more than an afternoon.

## What's there

- livia offers `wlr-gamma-control-unstable-v1` (the scene applies a client's gamma table to each output; `protocols.c`).
- callia knows where the time zone is (`zone_place`, from tzdata) and works out sunrise and sunset for `[style] mode = auto`; the same times serve the night light.
- Nothing sets gamma today: no wlsunset or gammastep installed, and no program of the desktop's.

## Plan

1. **callia's gamma client** (C, beside the output-management client in `compositor.c`): binds the gamma manager, one control per output, and sets a table from a temperature in kelvin (the usual blackbody approximation, as wlsunset has it), gamma-corrected. A control that fails (another program holds it) is reported once and left alone.
2. **A schedule:** `[night] enabled`, `temperature` (default 4000 K), `from`/`to` ("sunset"/"sunrise" or HH:MM), eased over 30 minutes at each end; checked each minute with callia's clock tick. Outputs added later get the current temperature.
3. **Settings › Displays › Night light:** the switch, the temperature (a slider showing the warmth on a strip), the schedule, and "On until tomorrow" for now. A bar/dashboard toggle beside do not disturb.
4. **Checks:** headless livia with a gamma-capable output isn't available (pixman/headless has no gamma), so a unit test for the kelvin → table function, and a by-hand look on the laptop's panel.
