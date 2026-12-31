-- SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
-- SPDX-License-Identifier: GPL-3.0-only

-- Warlord: a computer player that expands onto metal at once, keeps every
-- factory building, and sends its army in waves that grow. Where the enemy
-- cannot be walked to it builds aircraft and hovercraft instead.
--
-- It reads unit records by what they do (extracts metal, makes energy,
-- builds, fights). The optional air wing and siege orders recognise stock
-- units by name. Other units use the general plan on any side or mod that
-- keeps those fields. It sees every unit, as the built-in player does.

local hooks = {}

-- Game ticks in one second, and how often the plan is looked at again.
local SECOND = 30
local STEP = 15
local DEBUG = false
-- Parts that would each need a name of their own: one Lua file holds 200 local
-- names at most.
local more = { strikes = 0, values = {}, seen = {} }

more.air = true
more.light_limit = 6
-- Advanced fighters that make an attack, and how many of them stay home.
more.push, more.keep = 10, 2
more.siege = true
more.nukes = true
more.silo_after, more.fusion = 0, {}
more.launchers = { ARMSILO = true, CORSILO = true }
more.long_guns = { ARMBRTHA = true, CORINT = true }
more.beam_guns = { ARMANNI = true, CORDOOM = true }
more.fusions = { ARMFUS = true, CORFUS = true, ARMCKFUS = true, CORCKFUS = true,
    ARMUWFUS = true, CORUWFUS = true }
more.wing, more.batteries = {}, {}
more.aircraft = { ARMHAWK = "fighter", CORVAMP = "fighter", ARMBRAWL = "gunship", CORAPE = "gunship" }
more.heavy = { ARMBRTHA = "cannon", CORINT = "cannon", ARMANNI = "beam", CORDOOM = "beam" }
-- A unit that has just died has no record any more.
function more.name(record)
    if record == nil then return "" end
    return string.upper(tostring(record.unitname))
end

local armed = false
local ready = false
local base, enemy_base, rally
-- Whether the match began with far more than the usual 1000 of each. Then
-- factories come first, since nothing has to be saved up for.
local rich_start = false
-- An ordinary ground unit, to ask the map what can be walked on.
local walker
local commander
local spots = {}

-- This seat's living units by id, each with the part it plays.
local builders, plants, army, reserve = {}, {}, {}, {}
local counts = { mex = 0, energy = 0, plant = 0, defence = 0, builder = 0 }
local kinds = {}        -- unit id -> the part counted for it
local busy_until = {}   -- builder id -> the tick it may be asked again
local waves, last_wave = 0, 0
local last_alarm = 0
-- Fighting units that never leave: they patrol the front of the base.
local guards = {}
-- Aircraft, by id, and the factories that make them.
local planes = {}
local air_plants = {}
-- What part each fighting unit plays, by id.
local roles = {}
-- The places the front line of guns stands on, the middle one first.
local front = {}
-- Guns standing, by id, and where this seat was shot at lately.
local guns = {}
local hits = {}
-- Where guns were lost: a place that eats them gets no more for a while.
local lost_guns = {}

local function num(value)
    if type(value) == "number" then return value end
    if type(value) == "userdata" or type(value) == "table" then
        local ok, result = pcall(function() return value:tonumber() end)
        if ok and type(result) == "number" then return result end
    end
    return 0
end

local function field(record, key)
    if record == nil then return 0 end
    return num(record[key])
end

local function land(record)
    return field(record, "minwaterdepth") <= 0
end

-- Has a builder help a factory. Ordered again, it walks to a new place and starts
-- over, so one that is already at it is left alone.
more.aided = {}
function more.at_it(builder)
    local aid = more.aided[builder.id]
    if aid == nil or aid.target.alive ~= true then return false end
    local order = builder:head_order()
    return order == "HelpBuild" or order == "Follow_Ground"
end

function more.assist(builder, target)
    local aid = more.aided[builder.id]
    if aid ~= nil and aid.target.id == target.id and more.at_it(builder) then return true end
    if builder:guard(target) ~= true then return false end
    more.aided[builder.id] = { target = target }
    return true
end

local function structure(record)
    return record.bmcode == 0
end

local function is_mex(record)
    return structure(record) and field(record, "extractsmetal") > 0
end

-- A metal converter: energy in, metal out.
local function is_maker(record)
    return structure(record) and field(record, "makesmetal") > 0 and field(record, "energyuse") > 0
end

-- A building whose whole job is to hold more metal or energy. Factories hold
-- a little as well and do not count.
local function store_kind(record)
    if not structure(record) or record.builder == true or record.canattack == true then return nil end
    if field(record, "metalstorage") >= 500 then return "metal_store" end
    if field(record, "energystorage") >= 1000 then return "energy_store" end
    return nil
end

-- How much energy a building of this record makes on this map.
-- A power plant that has to stand on a vent. Nothing in its record says so but
-- the yard map, which a brain does not see: its name gives it away.
local function is_geo(record)
    return structure(record) and field(record, "energymake") >= 100
        and string.find(string.upper(tostring(record.unitname)), "GEO", 1, true) ~= nil
end

local function is_radar(record)
    return structure(record) and field(record, "radardistance") >= 800 and land(record)
        and record.canattack ~= true and record.builder ~= true
end

local function energy_output(record)
    if not structure(record) or field(record, "makesmetal") > 0 then return 0 end
    if field(record, "extractsmetal") > 0 then return 0 end
    local made = field(record, "energymake") - field(record, "energyuse")
    local wind = field(record, "windgenerator")
    if wind > 0 then
        local low, high = num(game.map.wind_min), num(game.map.wind_max)
        -- A windmill makes its full figure only in a wind of 5000; in less
        -- it makes that share. The guess leans to the low end of the map's range:
        -- extractors stop when the power does, so a steady source is worth more.
        made = math.max(made, wind * math.min(1, (low * 1.5 + high * 0.5) / 2 / 5000))
    end
    return made
end

-- Whether the enemy can be walked to. When it cannot (islands, a sea in the
-- way) the army is built from what can still get there: aircraft, hovercraft
-- and the like. Set once the bases are known.
local air_war = false
local base_point, enemy_point
local reach_cache = {}

local function can_reach(record)
    if record.canfly == true then return air_war end
    if base_point == nil then return true end
    local key = record.unitname
    local known = reach_cache[key]
    if known ~= nil then return known end
    local ok, result = pcall(function() return game.map:reachable(base_point, enemy_point, record) end)
    known = (not ok) or result ~= false
    reach_cache[key] = known
    return known
end

local function is_combat(record)
    return record.canmove == true and record.canattack == true and record.builder ~= true
        and record.commander ~= true and land(record)
        and field(record, "kamikaze") == 0 and field(record, "buildcostmetal") > 0
        and can_reach(record)
end

local function is_constructor(record)
    return record.canmove == true and record.builder == true and record.commander ~= true
        and (record.canfly ~= true or air_war) and land(record)
end

-- What a gun building shoots at: "air", "ground", or nil for one that is no
-- use as a guard (missile silos, torpedo launchers, anti-missile sites).
local gun_kinds = {}
local function gun_kind(record)
    local key = record.unitname
    local known = gun_kinds[key]
    if known == nil then
        known = false
        local name = record.weapon1
        local weapon
        if type(name) == "string" and name ~= "" then weapon = weapons[name] end
        if weapon ~= nil and weapon.stockpile ~= true and weapon.interceptor ~= true
            and weapon.waterweapon ~= true and field(weapon, "range") > 0 then
            -- Missile towers can hit the ground too, but it is the sky they are for.
            local missile = weapon.guidance == true and weapon.tracks == true and field(weapon, "range") >= 500
            known = (weapon.toairweapon == true or missile) and "air" or "ground"
        end
        gun_kinds[key] = known
    end
    return known or nil
end

-- What part a fighting unit plays. "front" goes first and takes the fire,
-- "support" shoots from behind it, and "sky" is there for the aircraft. Of
-- aircraft, a "bomber" hits things on the ground and a "fighter" other
-- aircraft. Nil is one that this brain has no use for (torpedo bombers).
local role_cache = {}
local function role_of(record)
    local key = record.unitname
    local known = role_cache[key]
    if known == nil then
        known = false
        local name = record.weapon1
        local weapon
        if type(name) == "string" and name ~= "" then weapon = weapons[name] end
        if weapon ~= nil then
            local range = field(weapon, "range")
            local seeks = weapon.guidance == true and weapon.tracks == true
            if record.canfly == true then
                if weapon.waterweapon == true then known = false
                elseif weapon.dropped == true or record.hoverattack == true then known = "bomber"
                else known = "fighter" end
            elseif weapon.toairweapon == true or seeks then known = "sky"
            elseif range >= 380 then known = "support"
            else known = "front" end
        end
        role_cache[key] = known
    end
    return known or nil
end

local function is_defence(record)
    return structure(record) and record.canattack == true and record.builder ~= true
        and land(record) and field(record, "buildcostmetal") > 0 and gun_kind(record) ~= nil
end

-- What a factory of this record builds, read once.
local plant_menus = {}
local function plant_menu(record)
    local key = record.unitname
    local menu = plant_menus[key]
    if menu ~= nil then return menu end
    menu = { combat = {}, constructors = {}, air = {} }
    local list = game.build_list(record)
    if type(list) == "table" then
        for index = 1, #list do
            local built = list[index]
            if built.canfly == true and built.builder == true and built.commander ~= true then
                menu.air_builder = built
            end
            local role = more.aircraft[more.name(built)]
            if role and built.canfly == true and built.canattack == true then menu[role] = built end
            if is_combat(built) then menu.combat[#menu.combat + 1] = built
            elseif is_constructor(built) then menu.constructors[#menu.constructors + 1] = built
            elseif built.canfly == true and built.canattack == true and built.builder ~= true
                and role_of(built) ~= nil then menu.air[#menu.air + 1] = built end
        end
    end
    table.sort(menu.combat, function(a, b)
        return field(a, "buildcostmetal") < field(b, "buildcostmetal")
    end)
    plant_menus[key] = menu
    return menu
end

local function is_plant(record)
    if not (structure(record) and record.builder == true and land(record)) then return false end
    return #plant_menu(record).combat > 0
end

-- A factory for aircraft alone. Where the whole war is in the air it counts
-- as an ordinary one.
local function is_air_plant(record)
    if air_war or not (structure(record) and record.builder == true and land(record)) then return false end
    local menu = plant_menu(record)
    return #menu.combat == 0 and #menu.air > 0
end

-- A unit with nothing to do. A new unit left waiting on the factory floor
-- ("Park") counts, and so does a builder that was only lending a hand.
local helping = {}

local function free(unit)
    local kind, _, idle = unit:head_order()
    if kind == nil or idle == true or kind == "Park" then return true end
    if helping[unit.id] == true then return true end
    -- A flying builder with nothing to do circles the base: it can be called on.
    if unit.type.canfly == true and unit.type.builder == true and string.find(kind, "Patrol", 1, true) then return true end
    -- A builder still "moving" long after it was told to step aside is stuck.
    return kind == "Move_Ground" and kinds[unit.id] == "builder"
end

local function alive(unit)
    return unit ~= nil and unit.alive == true
end

local function at(unit)
    return num(unit.x), num(unit.z)
end

local function distance2(ax, az, bx, bz)
    local dx, dz = ax - bx, az - bz
    return dx * dx + dz * dz
end

local function count_of(list)
    local count = 0
    for _, unit in pairs(list) do
        if alive(unit) then count = count + 1 end
    end
    return count
end

local function hard() return me.difficulty == "hard" end
local function easy() return me.difficulty == "easy" end

-- The first wave's size, and how much each later wave adds.
local function wave_size()
    local first, more, most = 8, 4, 32
    if easy() then first, more, most = 14, 6, 30 end
    if me.difficulty == "medium" then first, more, most = 10, 5, 32 end
    return math.min(first + waves * more, most)
end

local function find_commander()
    local found
    me:each_unit(function(unit)
        if found == nil and unit.type ~= nil and unit.type.commander == true then found = unit end
    end)
    return found
end

-- The metal under a 3 by 3 building whose middle cell is this one.
local function metal_under(cx, cz)
    local map, sum = game.map, 0
    for dz = -1, 1 do
        for dx = -1, 1 do sum = sum + num(map:metal(cx + dx, cz + dz)) end
    end
    return sum
end

-- One spot for each place an extractor can stand: the cell where it covers
-- the most metal. Deposits that touch share a spot when only one extractor
-- fits on them.
more.sites = {}
local function find_spots()
    local cells = game.map:metal_spots()
    if type(cells) ~= "table" then return end
    local found = {}
    for index = 1, math.min(#cells, 600) do
        -- A deposit's cell is its top-left corner; the metal is the 3 by 3 block from there.
        local mx, mz = cells[index].cx + 1, cells[index].cz + 1
        local cx, cz, most = mx, mz, metal_under(mx, mz)
        for dz = -1, 1 do
            for dx = -1, 1 do
                local sum = metal_under(mx + dx, mz + dz)
                if sum > most then cx, cz, most = mx + dx, mz + dz, sum end
            end
        end
        found[index] = { cx = cx, cz = cz, metal = most, order = index }
    end
    table.sort(found, function(a, b)
        if a.metal ~= b.metal then return a.metal > b.metal end
        return a.order < b.order
    end)
    for index = 1, #found do
        local new, taken = found[index], false
        for other = 1, #spots do
            if math.abs(spots[other].cx - new.cx) < 3 and math.abs(spots[other].cz - new.cz) < 3 then
                taken = true
                break
            end
        end
        if not taken and new.metal > 0 then
            spots[#spots + 1] = {
                cx = new.cx, cz = new.cz, metal = new.metal,
                x = new.cx * 16 + 8, z = new.cz * 16 + 8, held = nil, retry = 0,
            }
        end
    end
end

-- The first four start positions of a map are the real ones, one to a corner as
-- a rule. A free one next door is taken as our own. The map's further positions
-- only count when there is none.
function more.find_outpost(rows)
    if not hard() then return end
    local starts = game.map:starts() or {}
    for from = 1, 5, 4 do
        if #more.sites == 0 then more.pick_sites(rows, starts, from, from == 1 and 4 or #starts) end
    end
end

function more.pick_sites(rows, starts, from, to)
    local list = {}
    for number = from, math.min(to, #starts) do
        local x, z = num(starts[number].x), num(starts[number].z)
        local taken = distance2(x, z, base.x, base.z) < 600 * 600 or distance2(x, z, enemy_base.x, enemy_base.z) < 600 * 600
        for index = 1, #rows do
            local row = rows[index]
            if row.start_x ~= nil and distance2(x, z, num(row.start_x), num(row.start_z)) < 600 * 600 then taken = true end
        end
        local site = { x = math.floor(x), z = math.floor(z), d = distance2(x, z, base.x, base.z), spots = {}, lines = 0, tries = 0, after = 0 }
        site.far = site.d > distance2(x, z, enemy_base.x, enemy_base.z) * 1.1
        for index = 1, #spots do
            if distance2(spots[index].x, spots[index].z, x, z) < 750 * 750 then site.spots[#site.spots + 1] = spots[index] end
        end
        -- Only what lies next door: across the map it is too far to walk and to hold.
        if not taken and #site.spots > 1 and not site.far and site.d < 2500 * 2500 then list[#list + 1] = site end
    end
    table.sort(list, function(a, b)
        if a.d ~= b.d then return a.d < b.d end
        return a.x < b.x
    end)
    for index = 1, math.min(#list, 2) do
        local site = list[index]
        more.sites[index] = site
        if DEBUG then print(string.format("site %d at %d,%d with %d spots, %.0f away%s", index, site.x, site.z, #site.spots, math.sqrt(site.d), "")) end
    end
end

-- The vents, one entry for each, and the radar towers and wrecks known of.
local vents = {}
local radars = 0
local wrecks = {}
-- The extractors standing, by id, and the plainest one's rate.
local mines = {}
local mine_rate

local function find_vents()
    local cells = game.map:geo_spots()
    if type(cells) ~= "table" then return end
    for index = 1, math.min(#cells, 100) do
        local x, z = cells[index].cx * 16 + 8, cells[index].cz * 16 + 8
        local known = false
        for other = 1, #vents do
            if distance2(vents[other].x, vents[other].z, x, z) < 80 * 80 then known = true break end
        end
        if not known then vents[#vents + 1] = { x = x, z = z, retry = 0 } end
    end
end

local function prepare()
    if ready then return true end
    commander = find_commander()
    if commander == nil then return false end
    local list = game.build_list(commander.type)
    if type(list) ~= "table" or #list == 0 then return false end
    local bx, bz = at(commander)
    base = { x = bx, z = bz }
    -- The enemy's start where the match tells it, the map's far side otherwise.
    local ex, ez = num(game.map.world_width) - bx, num(game.map.world_height) - bz
    local rows = me:players()
    local nearest
    for index = 1, #rows do
        local row = rows[index]
        if row.player ~= me.player and row.allied ~= true and row.start_x ~= nil then
            local x, z = num(row.start_x), num(row.start_z)
            local d = distance2(bx, bz, x, z)
            if nearest == nil or d < nearest then nearest, ex, ez = d, x, z end
        end
    end
    enemy_base = { x = math.floor(ex), z = math.floor(ez) }
    base_point = { x = math.floor(bx), z = math.floor(bz) }
    enemy_point = enemy_base
    -- Can an ordinary ground unit walk there? Asked of the first ground
    -- fighter the commander's own factories make.
    for index = 1, #list do
        local record = list[index]
        if record.bmcode == 0 and record.builder == true then
            local made = game.build_list(record)
            local asked = false
            if type(made) == "table" then
                for other = 1, #made do
                    local unit = made[other]
                    if unit.canmove == true and unit.canattack == true and unit.canfly ~= true
                        and unit.builder ~= true and land(unit) and field(unit, "maxwaterdepth") < 200 then
                        local ok, result = pcall(function() return game.map:reachable(base_point, enemy_point, unit) end)
                        if ok and result == false then air_war = true end
                        asked, walker = ok, unit
                        break
                    end
                end
            end
            if asked then break end
        end
    end
    local length = math.sqrt(distance2(bx, bz, ex, ez))
    local step = length > 1 and math.min(320, length / 3) / length or 0
    rally = { x = math.floor(bx + (ex - bx) * step), z = math.floor(bz + (ez - bz) * step) }
    -- The front line: a place straight ahead of the base and one on each side.
    if length > 1 then
        local ux, uz = (ex - bx) / length, (ez - bz) / length
        local ahead = math.min(hard() and 900 or 430, length * (hard() and 0.28 or 1 / 3))
        local wing = hard() and 380 or 260
        for _, side in ipairs({ 0, -wing, wing }) do
            local x, z = bx + ux * ahead - uz * side, bz + uz * ahead + ux * side
            front[#front + 1] = {
                x = math.floor(math.max(64, math.min(num(game.map.world_width) - 64, x))),
                z = math.floor(math.max(64, math.min(num(game.map.world_height) - 64, z))),
                shut = 0,
            }
        end
    end
    rich_start = rich_start or me.tick < 60 * SECOND and num(me.metal) >= 4000 and num(me.energy) >= 4000
    find_spots()
    more.find_outpost(rows)
    find_vents()
    for index = 1, #list do
        if is_mex(list[index]) and land(list[index]) then mine_rate = field(list[index], "extractsmetal") end
    end
    if DEBUG then print("patches " .. #spots .. " surface_metal " .. tostring(game.map.surface_metal) .. " air_war " .. tostring(air_war)) end
    ready = true
    return true
end

-- Every record a builder may build, read from its own list.
local menus = {}
local function builder_menu(record)
    local key = record.unitname
    local menu = menus[key]
    if menu ~= nil then return menu end
    menu = { mex = nil, energy = {}, plants = {}, defences = {}, makers = {}, air_plants = {} }
    local list = game.build_list(record)
    if type(list) == "table" then
        for index = 1, #list do
            local built = list[index]
            if land(built) and structure(built) then
                if more.nukes and hard() and more.launchers[more.name(built)] then menu.silo = built
                elseif more.nukes and hard() and more.fusions[more.name(built)] then
                    -- Fusion may also provide storage. Keep it in the power build list.
                    menu.energy[#menu.energy + 1] = built
                elseif built.isairbase == true then
                    if menu.pad == nil or field(built, "buildcostmetal") < field(menu.pad, "buildcostmetal") then menu.pad = built end
                elseif is_mex(built) then
                    if menu.mex == nil or field(built, "extractsmetal") > field(menu.mex, "extractsmetal") then
                        menu.mex = built
                    end
                elseif is_maker(built) then menu.makers[#menu.makers + 1] = built
                elseif store_kind(built) ~= nil then
                    local kind = store_kind(built)
                    if menu[kind] == nil then menu[kind] = built end
                elseif is_plant(built) then menu.plants[#menu.plants + 1] = built
                elseif is_air_plant(built) then menu.air_plants[#menu.air_plants + 1] = built
                elseif is_defence(built) then menu.defences[#menu.defences + 1] = built
                elseif is_geo(built) then menu.geo = built
                elseif is_radar(built) then
                    if menu.radar == nil or field(built, "buildcostmetal") < field(menu.radar, "buildcostmetal") then menu.radar = built end
                elseif energy_output(built) > 0 then menu.energy[#menu.energy + 1] = built end
            end
        end
    end
    -- One that makes fusion plants, silos or guns that reach across the map is
    -- of the second level: dear, and worth more at home than anywhere else.
    if type(list) == "table" then
        for index = 1, #list do
            local name = more.name(list[index])
            if more.fusions[name] or more.launchers[name] or more.long_guns[name] then menu.second = true end
        end
    end
    menus[key] = menu
    return menu
end

-- Whether a soldier can walk to the enemy is asked from the middle of the base,
-- and once that is built over the answer is no for everybody: a factory first
-- looked at then seemed to make nothing of use, and was never built. So every
-- factory that can be had, by way of any builder, is looked at in the first
-- seconds, one a step.
function more.look_ahead()
    if more.ahead == nil then
        if not alive(commander) then return end
        more.ahead, more.ahead_seen, more.ahead_at = { commander.type }, {}, 0
    end
    while more.ahead_at < #more.ahead do
        more.ahead_at = more.ahead_at + 1
        local record = more.ahead[more.ahead_at]
        local list = game.build_list(record)
        if type(list) == "table" then
            for index = 1, #list do
                local built = list[index]
                local name = more.name(built)
                if built.builder == true and not more.ahead_seen[name] and land(built) then
                    more.ahead_seen[name] = true
                    more.ahead[#more.ahead + 1] = built
                end
            end
        end
        if structure(record) then
            plant_menu(record)
            return
        end
    end
end

function more.second(builder)
    return hard() and builder_menu(builder.type).second == true
end

-- Whether a place is at home: round the base, and well behind the front line.
function more.homely(x, z)
    if distance2(x, z, base.x, base.z) > 1700 * 1700 then return false end
    local ex, ez = enemy_base.x - base.x, enemy_base.z - base.z
    local whole = math.max(math.sqrt(ex * ex + ez * ez), 1)
    local ahead = ((x - base.x) * ex + (z - base.z) * ez) / whole
    local line = whole * 0.4
    if #front > 0 then line = ((front[1].x - base.x) * ex + (front[1].z - base.z) * ez) / whole end
    return ahead <= math.max(500, math.min(1300, line - 350))
end

local function metal_income() return num(me.metal_produced) end
local function energy_income() return num(me.energy_produced) end

local function energy_short()
    local stored, room = num(me.energy), math.max(num(me.energy_storage), 1)
    if stored < room * 0.3 then return true end
    -- A full store means there is enough, whatever the wind is doing.
    if stored > room * 0.85 then return false end
    return energy_income() < 25 + (hard() and 13 or 18) * metal_income() + 30 * counts.plant
        + (more.scarce() and 150 or 0)
end

-- Whether so many of the seat's units are in use that another building would
-- take the place of a soldier.
local function crowded(share)
    local limit = game.unit_limit
    return type(limit) == "number" and me.unit_count ~= nil and num(me:unit_count()) > limit * share
end

-- Measured against the store, but never more than a big building costs, so
-- that extra storage does not make it sit on its metal.
local function metal_floating()
    return num(me.metal) > math.min(math.max(num(me.metal_storage), 1) * 0.55, 1200)
end

-- Converters, the ones that waste least energy first. The first `makers_on`
-- of them are running.
local makers = {}
local makers_on = 0
local stores = 0
local maker_wait = 0
-- Energy thrown away each second because the store is full, smoothed.
local overflow = 0
local maker_order_after, store_order_after = 0, 0

local function add_maker(unit)
    local record = unit.type
    local use = field(record, "energyuse")
    local entry = { unit = unit, id = unit.id, use = use, rate = field(record, "makesmetal") / use }
    local slot = #makers + 1
    for index = 1, #makers do
        if entry.rate > makers[index].rate then slot = index break end
    end
    table.insert(makers, slot, entry)
    if slot <= makers_on then
        makers_on = makers_on + 1
        unit:on(true)
    else
        unit:on(false)
    end
end

local function drop_maker(id)
    for index = 1, #makers do
        if makers[index].id == id then
            table.remove(makers, index)
            if index <= makers_on then makers_on = makers_on - 1 end
            return
        end
    end
end

-- Runs converters on spare energy only. Extractors, factories and the
-- commander's gun need energy too, so converters are the first thing off.
-- The two marks stand well apart so that they do not flicker.
local function mind_makers()
    local stored, room = num(me.energy), math.max(num(me.energy_storage), 1)
    local waste = 0
    if stored >= room * 0.97 then waste = math.max(0, num(me.energy_produced) - num(me.energy_spent)) end
    overflow = overflow * 0.95 + waste * 0.05
    if me.tick < maker_wait then return end
    -- The D-gun takes 500 at a time, so with the enemy near the energy is kept.
    if hard() and more.alarmed() and stored < 2000 then
        for index = 1, makers_on do makers[index].unit:on(false) end
        makers_on, maker_wait = 0, me.tick + 3 * SECOND
        return
    end
    -- The factories and guns need the rest of the store more than the metal.
    if stored < room * 0.5 then
        for index = 1, makers_on do makers[index].unit:on(false) end
        makers_on = 0
    elseif stored > room * (more.scarce() and 0.7 or 0.9) and makers_on < #makers then
        makers_on = makers_on + 1
        makers[makers_on].unit:on(true)
        maker_wait = me.tick + SECOND
    end
end

-- Ground kept open around each factory, built or ordered, so new units can
-- drive out. A factory walled in by its own base builds nothing.
local yards = {}

local function near_yard(x, z, gap)
    for index = 1, #yards do
        local yard = yards[index]
        if distance2(x, z, yard.x, yard.z) < gap * gap then return true end
        -- The way out of the door, to the south, stays open for everybody.
        if math.abs(x - yard.x) < 88 and z > yard.z and z < yard.z + 260 then return true end
    end
    return false
end

local function drop_stale_yards()
    for index = #yards, 1, -1 do
        local yard = yards[index]
        if yard.built ~= true and me.tick - yard.tick >= 150 * SECOND then table.remove(yards, index) end
    end
end

local function plant_orders_now()
    local n = 0
    for index = 1, #yards do
        local yard = yards[index]
        if yard.built ~= true and me.tick - yard.tick < 150 * SECOND then n = n + 1 end
    end
    return n
end

-- Orders a building near a point. Tries a few points around it and skips
-- sites that would crowd a factory. `gap` is the room to leave.
-- Streets: strips of ground left unbuilt so builders and new units are not
-- walled in by their own base.
local function on_street(x, z)
    return x % 288 < 96 or z % 288 < 96
end

-- Sites that did not work out, left alone for a while.
local bad_sites = {}
local function is_bad_site(x, z)
    for index = #bad_sites, 1, -1 do
        local site = bad_sites[index]
        if me.tick > site.till then
            table.remove(bad_sites, index)
        elseif distance2(x, z, site.x, site.z) < 80 * 80 then
            return true
        end
    end
    return false
end

-- Factories open to the south (facing 0). The ground outside the door must be
-- clear and lead back to the base, or everything built there is trapped. On
-- cramped ground a narrower way out will do (`tight`).
-- The movement map leaves out rocks, wrecks and buildings, so the ground is
-- also tried with a small building (`probe`), as the game itself would.
more.outside = {}
function more.look_outside(...)
    if me.tick < (more.outside_after or 0) then return end
    more.outside_after = me.tick + 10 * SECOND
    local list = {}
    for _, group in ipairs({ ... }) do
        local n = 0
        for _, unit in pairs(group) do
            if n < 2 and alive(unit) and unit.type.canfly ~= true then
                local x, z = at(unit)
                -- Not one who has only just come out, or never did.
                if not more.at_door(x, z) then
                    list[#list + 1], n = { x = math.floor(x), z = math.floor(z) }, n + 1
                end
            end
        end
    end
    more.outside = list
end

function more.at_door(x, z)
    for index = 1, #yards do
        if distance2(x, z, yards[index].x, yards[index].z) < 200 * 200 then return true end
    end
    return false
end

local function door_open(record, x, z, tight, probe)
    local menu = plant_menu(record)
    local unit = menu.constructors[1] or menu.combat[#menu.combat]
    if unit == nil then return true end
    local ok, result = pcall(function()
        local cx, cz = math.floor(x / 16), math.floor(z / 16)
        local side = tight and 1 or 2
        -- From where it is built to the door, and the first steps outside.
        for dz = 0, hard() and 4 or -1 do
            for dx = -1, 0 do
                if game.map:passable(unit, cx + dx, cz + dz) == 0 then return false end
            end
        end
        for dz = 5, tight and 7 or 12 do
            for dx = -side, side do
                if game.map:passable(unit, cx + dx, cz + dz) == 0 then return false end
            end
        end
        if probe ~= nil then
            for dz = 80, tight and 112 or 176, 32 do
                for dx = tight and 0 or -32, tight and 0 or 32, 32 do
                    local spot = { x = math.floor(x + dx), z = math.floor(z + dz) }
                    if select(3, brain.place(probe, spot, 0, 0)) == nil then return false end
                end
            end
        end
        local door = { x = math.floor(x), z = math.floor(z + (tight and 112 or 176)) }
        if game.map:reachable(door, base_point, unit) ~= false
            or game.map:reachable(door, enemy_point, unit) ~= false then return true end
        -- Both of those are built over sooner or later, and nothing reaches them
        -- then. Soldiers who have walked out show where the open ground is.
        if hard() then
            for index = 1, #more.outside do
                if game.map:reachable(door, more.outside[index], unit) ~= false then return true end
            end
        end
        return false
    end)
    return (not ok) or result
end

-- Whether the way past this place is narrow. A building put there, be it one
-- windmill, shuts the army in.
-- The land round the base as it was at the start. The game's own answer counts
-- buildings as walls, so a growing base would take every gap between its own
-- buildings for a pass and find no room for more.
more.land = { cells = {}, half = 110, row = nil, ready = false }

function more.survey()
    local land = more.land
    if land.ready or walker == nil or base == nil then return end
    if land.row == nil then
        land.cx, land.cz = math.floor(base.x / 16), math.floor(base.z / 16)
        land.row, land.wide = -land.half, land.half * 2 + 1
    end
    for _ = 1, 40 do
        if land.row > land.half then
            land.ready = true
            return
        end
        for dx = -land.half, land.half do
            land.cells[(land.row + land.half) * land.wide + dx + land.half + 1] =
                game.map:passable(walker, land.cx + dx, land.cz + land.row) or 0
        end
        land.row = land.row + 1
    end
end

function more.passable(cx, cz)
    local land = more.land
    if land.ready then
        local dx, dz = cx - land.cx, cz - land.cz
        if dx >= -land.half and dx <= land.half and dz >= -land.half and dz <= land.half then
            return land.cells[(dz + land.half) * land.wide + dx + land.half + 1]
        end
    end
    return game.map:passable(walker, cx, cz)
end

-- A start position that nobody plays from has a player's worth of metal and room
-- round it. Each gets a builder of its own, the nearest one first, that makes a
-- second base of it: extractors, a missile tower, solar plants, more towers.
more.settlers = {}
function more.site_of(builder)
    local id = builder.id
    if more.settlers[id] ~= nil then return more.settlers[id] end
    if more.second(builder) then return nil end
    for index = 1, #more.sites do
        local site = more.sites[index]
        if counts.builder < (index > 1 and 5 or 1) then return nil end
        if (site.owner == nil or not alive(site.owner)) and site.tries < 4 and me.tick >= site.after then
            if site.owner ~= nil then
                -- The last one was killed there: not again at once.
                site.owner, site.after = nil, me.tick + 60 * SECOND
                return nil
            end
            site.owner, site.tries = builder, site.tries + 1
            more.settlers[id] = site
            if DEBUG then print("site " .. index .. " gets a builder") end
            return site
        end
    end
    return nil
end

function more.settle(builder, menu)
    if #more.sites == 0 or menu.mex == nil or air_war or more.metal_map() then return false end
    local site = more.site_of(builder)
    if site == nil or more.danger(site.x, site.z) then return false end
    local x, z = at(builder)
    local best, best_distance
    local held = 0
    for index = 1, #site.spots do
        local spot = site.spots[index]
        if spot.held ~= nil then held = held + 1
        elseif spot.by == nil and spot.retry <= me.tick and not more.danger(spot.x, spot.z) then
            local d = distance2(x, z, spot.x, spot.z)
            if best == nil or d < best_distance then best, best_distance = spot, d end
        end
    end
    if best ~= nil then
        if more.build_on(builder, menu.mex, best) then
            best.retry, best.by = me.tick + 90 * SECOND, builder.id
            return true
        end
        best.retry = me.tick + 60 * SECOND
    end
    -- Metal is all that is wanted from there until the factories at home stand.
    if held == 0 or counts.plant < 4 or crowded(0.8) then return false end
    -- One tower for the first metal there, a second and third as it grows.
    local towers = math.min(3, 1 + math.floor(site.lines / 3))
    if more.guns_near(site.x, site.z, 700, "air") < towers and more.tower(builder, menu, site.x, site.z, 260) then return true end
    if site.lines < 10 and metal_income() >= 10 and num(me.energy) < num(me.energy_storage) * 0.97
        and more.site_power(builder, menu, site) then
        site.lines = site.lines + 1
        return true
    end
    return false
end

local function in_a_pass(x, z)
    if walker == nil then return false end
    -- Inside the base a gap has to be really narrow to matter.
    local narrow = more.land.ready and distance2(x, z, base.x, base.z) < 900 * 900 and 10 or 16
    local cx, cz = math.floor(x / 16), math.floor(z / 16)
    for _, step in ipairs({ { 1, 0 }, { 0, 1 }, { 1, 1 }, { 1, -1 } }) do
        local open = 1
        for way = -1, 1, 2 do
            for far = 1, narrow do
                local state = more.passable(cx + step[1] * way * far, cz + step[2] * way * far)
                if state == 0 or state == nil then break end
                open = open + 1
            end
        end
        if open < narrow then return true end
    end
    return false
end

-- Whether a building here would cover a deposit that has no extractor yet.
local function covers_metal(record, x, z)
    local wide, deep = field(record, "footprintx") * 8 + 24, field(record, "footprintz") * 8 + 24
    for index = 1, #spots do
        local spot = spots[index]
        if spot.held == nil and math.abs(spot.x - x) < wide and math.abs(spot.z - z) < deep then return true end
    end
    return false
end

-- Plots kept free at the back for the buildings that need the most room.
more.lots, more.points, more.cursor = {}, nil, {}

function more.is_big(record)
    if more.name(record) == "CORGANT" then return true end
    return field(record, "buildcostmetal") > 900 and not is_plant(record)
        and math.max(field(record, "footprintx"), field(record, "footprintz")) >= 5
end

-- Only what makes units needs room round it. Behind the middle of the base
-- everything else stands wall to wall; ahead of it the streets stay open for
-- the army.
function more.packed(record, x, z)
    return hard() and rally ~= nil and not is_plant(record)
        and (x - base.x) * (rally.x - base.x) + (z - base.z) * (rally.z - base.z) < 0
end

function more.on_lot(record, x, z)
    if is_mex(record) or more.is_big(record) then return false end
    local wide = 72 + field(record, "footprintx") * 8
    for index = 1, #more.lots do
        local lot = more.lots[index]
        if math.abs(lot.x - x) < wide and math.abs(lot.z - z) < wide then return true end
    end
    return false
end

-- The places to build, nearest to the back of the base first. They lie in the
-- blocks between the streets and on the streets, three by three.
function more.plan()
    if more.points ~= nil or not more.land.ready or rally == nil then return end
    local far = math.max(math.sqrt(distance2(base.x, base.z, rally.x, rally.z)), 1)
    local bx = base.x - (rally.x - base.x) / far * 250
    local bz = base.z - (rally.z - base.z) / far * 250
    local points, blocks = {}, {}
    for i = math.floor((bx - 1400) / 288), math.floor((bx + 1400) / 288) do
        for j = math.floor((bz - 1400) / 288), math.floor((bz + 1400) / 288) do
            local x, z = i * 288 + 192, j * 288 + 192
            if more.ours(x, z, 0.8) then
                blocks[#blocks + 1] = { x = x, z = z, d = distance2(x, z, bx, bz) }
                for ox = -96, 96, 96 do
                    for oz = -96, 96, 96 do
                        points[#points + 1] = { x = x + ox, z = z + oz, d = distance2(x + ox, z + oz, bx, bz) }
                    end
                end
            end
        end
    end
    local function nearer(a, b)
        if a.d ~= b.d then return a.d < b.d end
        if a.x ~= b.x then return a.x < b.x end
        return a.z < b.z
    end
    table.sort(points, nearer)
    table.sort(blocks, nearer)
    more.points = points
    for index = 1, #blocks do
        local block = blocks[index]
        local clear = hard() and #more.lots < 2 and distance2(block.x, block.z, base.x, base.z) > 300 * 300
            and not near_yard(block.x, block.z, 190) and not in_a_pass(block.x, block.z)
        if clear then
            local cx, cz = math.floor(block.x / 16), math.floor(block.z / 16)
            for dx = -4, 4 do
                for dz = -4, 4 do
                    if more.passable(cx + dx, cz + dz) == 0 then clear = false end
                end
            end
            for at_spot = 1, #spots do
                if math.abs(spots[at_spot].x - block.x) < 90 and math.abs(spots[at_spot].z - block.z) < 90 then clear = false end
            end
        end
        if clear then more.lots[#more.lots + 1] = { x = block.x, z = block.z } end
    end
    if DEBUG then print("base plan: " .. #points .. " points, " .. #more.lots .. " lots") end
end

-- Goes through those places in order, a few at a time, and carries on from
-- there next time.
function more.scan(builder, record, gap)
    if more.points == nil then return false end
    local key = more.name(record)
    local from = more.cursor[key]
    if from == nil or me.tick > from.till then
        from = { index = 1, till = me.tick + 60 * SECOND }
        more.cursor[key] = from
    end
    for index = from.index, math.min(#more.points, from.index + 59) do
        local point = more.points[index]
        from.index = index + 1
        if not near_yard(point.x, point.z, gap) and not more.on_lot(record, point.x, point.z)
            and not more.on_line(record, point.x, point.z)
            and not is_bad_site(point.x, point.z) then
            local _, _, px, pz = brain.place(record, { x = point.x, z = point.z }, 32, 0)
            px, pz = math.floor(num(px)), math.floor(num(pz))
            if px ~= 0 and (more.packed(record, px, pz) or not on_street(px, pz)) and not covers_metal(record, px, pz) and not in_a_pass(px, pz)
                and not more.before_door(record, px, pz) and builder:build(record, { x = px, z = pz }, 0) == true then
                from.index = index
                return true, px, pz
            end
        end
    end
    return false
end

-- Whether a builder can walk to the ground before a factory's door.
-- What lies close by may be a long way round: across a river of lava, say. Only a
-- route that was found counts; the map's plain no is too often a wrong one.
function more.long_way(builder, x, z)
    if not hard() or air_war or builder.type.canfly == true then return false end
    local bx, bz = at(builder)
    local ok, route = pcall(function()
        return game.map:route({ x = math.floor(bx), z = math.floor(bz) }, { x = math.floor(x), z = math.floor(z) }, builder.type)
    end)
    if DEBUG and me.tick < 3000 then print(string.format("ROUTE %s from %.0f,%.0f to %.0f,%.0f straight %.0f", ok and route and tostring(route.length) or "none", bx, bz, x, z, math.sqrt(distance2(bx, bz, x, z)))) end
    if not ok or route == nil then return false end
    return num(route.length) > math.sqrt(distance2(bx, bz, x, z)) * 2 + 400
end

function more.can_walk(builder, x, z)
    if not hard() or air_war or builder.type.canfly == true then return true end
    local bx, bz = at(builder)
    local from = { x = math.floor(bx), z = math.floor(bz) }
    local to = { x = math.floor(x), z = math.floor(z + 112) }
    local ok, result = pcall(function() return game.map:reachable(from, to, builder.type) end)
    if ok and result == false then return false end
    return not more.long_way(builder, to.x, to.z)
end

local function place(builder, record, x, z, radius, gap, anywhere, compact)
    gap = gap or 190
    local plant = is_plant(record)
    local probe
    if plant then
        local menu = builder_menu(builder.type)
        probe = menu.energy[1] or menu.mex
    end
    local stays = more.second(builder)
    for try = 1, (compact and 16 or plant and 36 or 10) do
        local tx, tz = x, z
        if try > 1 then
            local spread = plant and try > 10 and try <= 20 and radius * 2 or radius
            -- Close by first, further out as tries fail.
            spread = math.max(60, math.floor(spread * math.min(1, try / 8)))
            if compact then spread = math.min(radius, spread) end
            if plant and try > 20 then spread = radius * 3 end
            tx = x + (brain.random(2 * spread + 1) - spread - 1)
            tz = z + (brain.random(2 * spread + 1) - spread - 1)
        end
        -- The last tries take any ground at all: a poor factory beats none.
        local desperate = plant and try > 30 and (counts.plant < 2 or metal_floating())
        local facing = plant and (hard() or not desperate) and 0 or brain.random(4) - 1
        local reach = try == 1 and radius or math.max(60, math.floor(radius / 3))
        local _, _, px, pz = brain.place(record, { x = math.floor(tx), z = math.floor(tz) }, reach, facing)
        -- Factories take less elbow room when the roomy tries find nothing.
        local room = plant and try > 10 and 215 or gap
        if px ~= nil and (not stays or more.homely(num(px), num(pz))) and (not compact or distance2(x, z, num(px), num(pz)) <= radius * radius)
            and not near_yard(num(px), num(pz), room) and (anywhere or (plant and try > 10) or more.packed(record, num(px), num(pz)) or not on_street(num(px), num(pz)))
            and not is_bad_site(num(px), num(pz)) and not more.on_lot(record, num(px), num(pz))
            and (is_mex(record) or not more.on_line(record, num(px), num(pz)))
            and (is_mex(record) or not more.before_door(record, num(px), num(pz)))
            and (not plant or not hard() or more.doorway_free(num(px), num(pz)))
            and (is_mex(record) or not (covers_metal(record, num(px), num(pz)) or in_a_pass(num(px), num(pz)))) and (not plant or (desperate and (not hard() or (counts.plant == 0 and me.tick > 60 * SECOND) or (counts.plant > 0 and door_open(record, num(px), num(pz), true, nil)))) or door_open(record, num(px), num(pz), try > 14, not desperate and probe or nil))
            and (not plant or not hard() or try > 14 or more.clear_of_metal(num(px), num(pz)))
            and (not plant or counts.plant > 0 or more.can_walk(builder, num(px), num(pz))) then
            if builder:build(record, { x = px, z = pz }, facing) == true then
                return true, num(px), num(pz)
            end
            return false
        end
    end
    return false
end

-- The energy building that gives the most for its metal and can be paid for.
-- Energy buildings that can be paid for, best first. A small economy wants
-- the most energy per metal; a big one wants the biggest plant it can fund,
-- since a field of windmills cannot keep up with many factories.
local function energy_choices(menu)
    local list = {}
    local purse = num(me.metal) + metal_income() * 90
    local rich = metal_income() >= 10 or (rich_start and num(me.metal) > 1000)
    for index = 1, #menu.energy do
        local record = menu.energy[index]
        local cost = math.max(field(record, "buildcostmetal"), 1)
        local made = energy_output(record)
        -- It must be affordable in energy too, or it starves everything else.
        local power = num(me.energy) + energy_income() * 45
        if cost <= purse and made > 0 and field(record, "buildcostenergy") <= power then
            list[#list + 1] = { record = record, score = rich and made or made / cost }
        end
    end
    table.sort(list, function(a, b) return a.score > b.score end)
    return list
end

-- Whether a builder can get to a metal patch. A no is asked again after two
-- minutes, since it may have been the builder that was boxed in.
local function spot_open(spot, builder)
    local record = builder.type
    -- Asked on island maps only. On land the answer is too often a wrong no,
    -- and a mine that cannot be built is simply tried again later.
    if record == nil or record.canfly == true or not air_war then return true end
    if spot.shut == nil then spot.shut, spot.open = {}, {} end
    local key = record.unitname
    if spot.open[key] then return true end
    if (spot.shut[key] or 0) > me.tick then return false end
    local ok, result = pcall(function()
        -- The deposit itself may be ground nobody can stand on, and a
        -- builder works from beside it: any side will do.
        local from = { x = math.floor(num(builder.x)), z = math.floor(num(builder.z)) }
        local answered = false
        for dz = -80, 80, 80 do
            for dx = -80, 80, 80 do
                local side = { x = math.floor(spot.x + dx), z = math.floor(spot.z + dz) }
                local meets = game.map:reachable(from, side, record)
                if meets == true then return true end
                if meets == false then answered = true end
            end
        end
        return not answered
    end)
    if (not ok) or result then
        spot.open[key] = true
        return true
    end
    spot.shut[key] = me.tick + 120 * SECOND
    return false
end

-- Whether a place is on this side of the map: no further from home than
-- `share` times its distance to the enemy's start.
function more.ours(x, z, share)
    if base == nil or enemy_base == nil or not hard() or air_war then return true end
    return distance2(x, z, base.x, base.z) <= distance2(x, z, enemy_base.x, enemy_base.z) * share * share
end

-- Builders do not walk up to armed enemies on the ground.
function more.danger(x, z)
    if not hard() then return false end
    for index = 1, #more.seen do
        local enemy = more.seen[index]
        if not enemy.flies and enemy.record.canattack == true and enemy.record.commander ~= true
            and distance2(x, z, enemy.x, enemy.z) < 500 * 500 then return true end
    end
    return false
end

-- Free metal at home, and how many builders are already on their way to some.
function more.home_metal()
    local open, going = 0, 0
    for index = 1, #spots do
        local spot = spots[index]
        if spot.held == nil then
            if spot.by ~= nil then going = going + 1
            elseif spot.retry <= me.tick and more.ours(spot.x, spot.z, 0.8) and not more.danger(spot.x, spot.z) then open = open + 1 end
        end
    end
    return open, going
end

local function nearest_spot(x, z, reach, builder, careful, compact)
    local stays = more.second(builder)
    -- Nearest first; one that turns out to be cut off is passed over.
    for _ = 1, 8 do
        local best, best_distance
        local tick = me.tick
        for index = 1, #spots do
            local spot = spots[index]
            if spot.held == nil and spot.retry <= tick and (not stays or more.homely(spot.x, spot.z))
                and not (spot.shut ~= nil and (spot.shut[builder.type.unitname] or 0) > tick)
                -- The commander keeps to its own side of the map.
                and not (careful and distance2(spot.x, spot.z, base.x, base.z) * 2.2
                    > distance2(spot.x, spot.z, enemy_base.x, enemy_base.z))
                and not (careful and hard() and counts.plant > 0 and distance2(spot.x, spot.z, base.x, base.z) > 900 * 900) then
                local d = distance2(x, z, spot.x, spot.z)
                -- A rich deposit is worth a longer walk than a poor one, but
                -- not across the map while the poor one lies next to the base.
                local near = d <= reach * reach and more.ours(spot.x, spot.z, 1.1) and not more.danger(spot.x, spot.z)
                if compact then
                    near = near and distance2(base.x, base.z, spot.x, spot.z) <= 384 * 384
                else
                    d = d * math.max(1, math.min(16, (2000 / math.max(spot.metal, 1)) ^ (hard() and 1 or 2)))
                end
                if near and (best_distance == nil or d < best_distance) then
                    best, best_distance = spot, d
                end
            end
        end
        if best == nil or spot_open(best, builder) then return best end
    end
    return nil
end

-- Ground that is metal all over. Anywhere else an extractor belongs on a
-- deposit and nowhere else: plain ground gives next to nothing.
local function metal_map()
    local ground = num(game.map.surface_metal)
    return ground >= 100 or (#spots == 0 and ground >= 20)
end
more.metal_map = metal_map

-- Orders an extractor onto a deposit. Where the best cell is taken (a wreck,
-- a rock) one cell to the side will do, as long as most of the metal is under it.
local shifts = { { 0, 0 }, { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } }
local function build_on(builder, record, spot)
    for index = 1, #shifts do
        local cx, cz = spot.cx + shifts[index][1], spot.cz + shifts[index][2]
        if index == 1 or metal_under(cx, cz) >= spot.metal * 0.6 then
            local px, pz = select(3, brain.place(record, { x = cx * 16 + 8, z = cz * 16 + 8 }, 0, 0))
            if px ~= nil and metal_under(math.floor(num(px) / 16), math.floor(num(pz) / 16)) >= spot.metal * 0.6
                and not near_yard(num(px), num(pz), 90) then
                return builder:build(record, { x = px, z = pz }, 0) == true
            end
        end
    end
    return false
end
more.build_on = build_on

more.no_metal = {}
local function try_mex(builder, menu, reach, compact)
    if menu.mex == nil or (more.no_metal[builder.id] or 0) > me.tick then return false end
    local x, z = at(builder)
    if metal_map() then
        if counts.mex >= 6 + counts.plant * 6 then return false end
        if compact then return (place(builder, menu.mex, x, z, 160, 150, true, true)) end
        -- Metal everywhere: mines go round the base, close together.
        return (place(builder, menu.mex, (x + base.x) / 2, (z + base.z) / 2, 360, 150, true))
    end
    -- A few of the nearest: one of them may have something standing on it.
    for _ = 1, 4 do
        local spot
        if builder == commander and counts.plant > 0 then
            -- The commander stays close to home once the base is going.
            if hard() then spot = nearest_spot(x, z, reach, builder, true)
            else spot = nearest_spot(base.x, base.z, reach, builder, true) end
        else
            spot = nearest_spot(x, z, reach, builder, builder == commander, compact)
        end
        if spot == nil then return false end
        if builder == commander and more.long_way(builder, spot.x, spot.z) then
            spot.retry = me.tick + 20 * SECOND
        elseif build_on(builder, menu.mex, spot) then
            spot.retry = me.tick + 60 * SECOND
            -- Ordered three times and still nothing there: it cannot be got at.
            spot.asked = (spot.asked or 0) + 1
            if hard() and spot.asked >= 3 then spot.asked, spot.retry = 0, me.tick + 240 * SECOND end
            spot.by = builder.id
            return true
        end
        if spot.retry <= me.tick then spot.retry = me.tick + 45 * SECOND end
        if DEBUG and distance2(spot.x, spot.z, base.x, base.z) < 900 * 900 then
            local px, pz = select(3, brain.place(menu.mex, { x = spot.x, z = spot.z }, 0, 0))
            print(string.format("NOMEX %.0f,%.0f placed %s yard %s", spot.x, spot.z, tostring(px ~= nil), tostring(near_yard(spot.x, spot.z, 90))))
        end
    end
    return false
end

-- Power, converters and stores go up near the builder when it is at home, which
-- saves it the walk; otherwise behind the base, away from the enemy.
-- Solar plants and other small buildings stand in straight lines, side by side,
-- with a lane between one line and the next, so that nobody is walled in.
more.lines = {}
more.lane = 56

function more.spot_fits(record, x, z)
    local _, _, px, pz = brain.place(record, { x = math.floor(x), z = math.floor(z) }, 0, 0)
    if px == nil then return false end
    px, pz = math.floor(num(px)), math.floor(num(pz))
    if near_yard(px, pz, 150) or is_bad_site(px, pz) or more.on_lot(record, px, pz)
        or covers_metal(record, px, pz) or in_a_pass(px, pz) then return false end
    return true, px, pz
end

-- Whether a building of this size would stand on a line or in its lanes.
function more.on_line(record, x, z, own)
    local hx, hz = field(record, "footprintx") * 8 + more.lane - 8, field(record, "footprintz") * 8 + more.lane - 8
    for index = 1, #more.lines do
        local line = more.lines[index]
        if line ~= own and x > line.left - hx and x < line.right + hx and z > line.top - hz and z < line.bottom + hz then
            return true
        end
    end
    return false
end

-- A new line from here to the right, as long as the ground allows, up to eight.
function more.try_line(record, x, z, least)
    local wide, deep = field(record, "footprintx") * 16, field(record, "footprintz") * 16
    local fits, px, pz = more.spot_fits(record, x, z)
    if not fits or more.on_line(record, px, pz) then return nil end
    local n = 1
    while n < 8 and more.spot_fits(record, px + n * wide, pz) and not more.on_line(record, px + n * wide, pz) do n = n + 1 end
    if n < least then return nil end
    return { name = more.name(record), x = px, z = pz, wide = wide, n = n, next = 0,
        left = px - wide / 2, right = px + (n - 0.5) * wide, top = pz - deep / 2, bottom = pz + deep / 2 }
end

function more.new_line(builder, record)
    local x, z = at(builder)
    local wide = field(record, "footprintx") * 16
    if builder == commander then
        -- Beside the commander, wherever the most fit in a row.
        local best
        for dz = -128, 128, 64 do
            for dx = -3, 0 do
                local line = more.try_line(record, x + (dx + 0.5) * wide, z + dz, 2)
                if line ~= nil and (best == nil or math.min(line.n, 5) > math.min(best.n, 5)) then best = line end
            end
        end
        return best
    end
    if more.points == nil or me.tick < (more.line_after or 0) then return nil end
    for least = 5, 2, -3 do
        local from = more.line_from or 1
        for index = from, math.min(#more.points, from + 39) do
            local point = more.points[index]
            if more.packed(record, point.x, point.z) or not on_street(point.x, point.z) then
                local line = more.try_line(record, point.x, point.z, least)
                if line ~= nil then return line end
            end
        end
    end
    more.line_from = (more.line_from or 1) + 40
    if more.line_from > #more.points then
        more.line_from, more.line_after = 1, me.tick + 60 * SECOND
    end
    return nil
end

function more.in_line(builder, record)
    local x, z = at(builder)
    local name = more.name(record)
    local reach = builder == commander and 420 or 1400
    for index = 1, #more.lines + 1 do
        local line = more.lines[index]
        if line == nil then
            line = more.new_line(builder, record)
            if line == nil then return false end
            more.lines[#more.lines + 1] = line
            if DEBUG then print(string.format("line of %d %s at %d,%d", line.n, name, line.x, line.z)) end
        end
        if line.name == name and distance2(x, z, line.x + line.next * line.wide, line.z) < reach * reach then
            while line.next < line.n do
                local fits, px, pz = more.spot_fits(record, line.x + line.next * line.wide, line.z)
                line.next = line.next + 1
                if fits and not more.before_door(record, num(px), num(pz)) and builder:build(record, { x = px, z = pz }, 0) == true then return true, px, pz end
            end
        end
    end
    return false
end

local place_loose
local function place_behind(builder, record)
    -- With a base's worth of power at home the rest goes where there is room.
    if hard() and builder ~= commander and counts.energy >= 14 and not is_plant(record) and not more.is_big(record) then
        local x, z = more.wide_place()
        if x ~= nil then
            local ok, px, pz = place(builder, record, x, z, 260, 100)
            if ok then return ok, px, pz end
        end
    end
    if hard() and not is_plant(record) and not more.is_big(record) and more.in_line(builder, record) then return true end
    return (place_loose(builder, record))
end

function place_loose(builder, record)
    local x, z = at(builder)
    -- The commander builds where it stands. It is slow on its feet, and every
    -- walk is time that the strongest builder of all builds nothing.
    if hard() and builder == commander and distance2(x, z, base.x, base.z) < 900 * 900 then
        for radius = 120, 360, 120 do
            local ok, px, pz = place(builder, record, x, z, radius, radius > 200 and 110 or 150, nil, true)
            if ok then return ok, px, pz end
        end
        -- What does not fit here is for the other builders, or for later.
        if counts.energy > 0 then return false end
    end
    if distance2(x, z, base.x, base.z) < 600 * 600 then
        local ok, px, pz = place(builder, record, x, z, 200)
        if ok then return ok, px, pz end
    end
    local far = math.max(math.sqrt(distance2(base.x, base.z, rally.x, rally.z)), 1)
    local bx = base.x - (rally.x - base.x) / far * 200
    local bz = base.z - (rally.z - base.z) / far * 200
    local ok, px, pz = place(builder, record, bx, bz, 420)
    if not ok then ok, px, pz = more.scan(builder, record, 150) end
    if not ok then ok, px, pz = place(builder, record, base.x, base.z, 700) end
    return ok, px, pz
end

-- Solar plants in lines round a second base.
function more.site_power(builder, menu, site)
    local record
    for _, choice in ipairs(energy_choices(menu)) do
        if not more.is_big(choice.record) and not is_geo(choice.record) then
            record = choice.record
            break
        end
    end
    if record == nil then return false end
    local line = site.line
    for _ = 1, 2 do
        if line ~= nil and line.name == more.name(record) then
            while line.next < line.n do
                local fits, px, pz = more.spot_fits(record, line.x + line.next * line.wide, line.z)
                line.next = line.next + 1
                if fits and not more.before_door(record, num(px), num(pz)) and builder:build(record, { x = px, z = pz }, 0) == true then return true end
            end
        end
        line = nil
        for _ = 1, 12 do
            line = more.try_line(record, site.x + brain.random(900) - 450, site.z + brain.random(900) - 450, 2)
            if line ~= nil then break end
        end
        if line == nil then return false end
        site.line = line
        more.lines[#more.lines + 1] = line
    end
    return false
end

more.power = {}
local function try_energy(builder, menu)
    -- What is already ordered or going up counts too. Without that every free
    -- builder answers the same shortage with a plant of its own.
    if hard() and counts.energy >= 3 then
        local going = 0
        for id, till in pairs(more.power) do
            if till < me.tick or (busy_until[id] or 0) < me.tick then more.power[id] = nil else going = going + 1 end
        end
        if going >= 1 + math.floor(metal_income() / 20)
            + (num(me.energy) < num(me.energy_storage) * 0.35 and metal_floating() and 2 or 0) then return false end
    end
    local list = energy_choices(menu)
    for index = 1, math.min(#list, 3) do
        if place_behind(builder, list[index].record) then
            more.power[builder.id] = me.tick + 45 * SECOND
            return true
        end
    end
    return false
end

-- Another converter, once energy is being thrown away with every converter
-- already running. The best one the spare energy can feed.
-- A plant on a vent gives as much as a dozen solar panels for a third of the
-- metal, so a vent in safe reach comes before any other power.
local function try_geo(builder, menu, reach)
    if menu.geo == nil or #vents == 0 then return false end
    -- Power beyond what the metal can use is metal wasted.
    if energy_income() > 150 + 30 * metal_income() then return false end
    if field(menu.geo, "buildcostmetal") > num(me.metal) + metal_income() * 60
        or field(menu.geo, "buildcostenergy") > num(me.energy) + energy_income() * 60 then return false end
    local x, z = at(builder)
    for _ = 1, 3 do
        local best, best_distance
        for index = 1, #vents do
            local vent = vents[index]
            if vent.held == nil and vent.retry <= me.tick
                and distance2(vent.x, vent.z, base.x, base.z) < distance2(vent.x, vent.z, enemy_base.x, enemy_base.z) then
                local d = distance2(x, z, vent.x, vent.z)
                if d < reach * reach and (best_distance == nil or d < best_distance) then best, best_distance = vent, d end
            end
        end
        if best == nil then return false end
        best.retry = me.tick + 120 * SECOND
        local px, pz = select(3, brain.place(menu.geo, { x = math.floor(best.x), z = math.floor(best.z) }, 64, 0))
        if px ~= nil and builder:build(menu.geo, { x = px, z = pz }, 0) == true then
            if DEBUG then print(string.format("vent order at %.0f,%.0f", num(px), num(pz))) end
            return true
        end
    end
    return false
end

-- A soldier only fires as far as somebody sees: one radar tower shows the
-- ground ahead of the base to all of them.
local radar_after = 0
local function try_radar(builder, menu)
    if menu.radar == nil or radars >= 1 or me.tick < radar_after or metal_income() < 9 then return false end
    radar_after = me.tick + 60 * SECOND
    return (place(builder, menu.radar, rally.x, rally.z, 240, 120, true))
end

-- What is left of dead units is metal for the taking.
local function try_wreck(builder, reach, home)
    if #wrecks == 0 or builder.type.canreclamate ~= true
        or num(me.metal) > num(me.metal_storage) * 0.5 then return false end
    local x, z = at(builder)
    local stays = more.second(builder)
    local best, best_score
    for index = #wrecks, 1, -1 do
        local wreck = wrecks[index]
        if wreck.till <= me.tick then table.remove(wrecks, index)
        elseif wreck.retry <= me.tick then
            local d = stays and not more.homely(wreck.x, wreck.z) and math.huge or math.sqrt(distance2(x, z, wreck.x, wreck.z))
            local score = wreck.metal / (d + 200)
            if d < reach and (home == nil or distance2(wreck.x, wreck.z, base.x, base.z) < home * home) and (best_score == nil or score > best_score) and more.ours(wreck.x, wreck.z, 1.1)
                and not more.danger(wreck.x, wreck.z) then best, best_score = wreck, score end
        end
    end
    if best == nil then return false end
    best.retry = me.tick + 40 * SECOND
    best.tries = (best.tries or 0) + 1
    if best.tries > 2 then best.till = 0 end
    return builder:reclaim({ x = math.floor(best.x), z = math.floor(best.z) }) == true
end

-- Whether this builder makes an extractor far better than the plain one.
local function better_mine(menu)
    return menu.mex ~= nil and mine_rate ~= nil and field(menu.mex, "extractsmetal") >= mine_rate * 2
end

-- The richest plain extractor in safe reach is taken down for a better one.
-- The deposit is kept for the builder that did it.
local function try_better_mine(builder, menu)
    if not better_mine(menu) or metal_map() or energy_income() < 400
        or metal_income() < 25 or count_of(army) + count_of(reserve) < 20 then return false end
    local cost = field(menu.mex, "buildcostmetal")
    if num(me.metal) + metal_income() * 60 < cost then return false end
    local x, z = at(builder)
    -- One that this builder has cleared comes first.
    for index = 1, #spots do
        local spot = spots[index]
        if spot.kept_for == builder.id then
            if spot.held == nil then
                spot.kept_for = nil
                spot.retry = me.tick + 90 * SECOND
                if build_on(builder, menu.mex, spot) then
                    if DEBUG then print("better mine at " .. spot.x .. "," .. spot.z) end
                    spot.by = builder.id
                    return true
                end
                spot.retry = 0
            else spot.kept_for = nil end
        end
    end
    local best, best_score
    for index = 1, #spots do
        local spot = spots[index]
        local mine = spot.held ~= nil and mines[spot.held] or nil
        if mine ~= nil and alive(mine) and spot.kept_for == nil
            and field(mine.type, "extractsmetal") < field(menu.mex, "extractsmetal") * 0.7 and spot.metal >= 900
            and (not hard() or more.homely(spot.x, spot.z)) and not more.before_door(menu.mex, spot.x, spot.z) then
            local score = spot.metal - math.sqrt(distance2(x, z, spot.x, spot.z)) * 0.4
            if best_score == nil or score > best_score then best, best_score = spot, score end
        end
    end
    if best == nil or builder:reclaim(mines[best.held]) ~= true then return false end
    best.kept_for = builder.id
    return true
end

-- Whether a building here would stand across the way out of a factory, one that
-- stands or one that is going up.
function more.before_door(record, x, z)
    if not hard() then return false end
    local wide, deep = field(record, "footprintx") * 8, field(record, "footprintz") * 8
    local function across(plant)
        if not alive(plant) or plant.type == nil or not is_plant(plant.type) or air_plants[plant.id] ~= nil then return false end
        local px, pz = at(plant)
        return math.abs(x - px) < 40 + wide and z > pz and z - deep < pz + 160
    end
    for _, plant in pairs(plants) do if across(plant) then return true end end
    for _, plant in ipairs(more.rising or {}) do if across(plant) then return true end end
    return false
end

-- Metal is rare: the store is empty and there is nothing left to mine at home.
function more.scarce()
    if not hard() or me.tick < 240 * SECOND or num(me.metal) > num(me.metal_storage) * 0.3 then return false end
    return metal_map() or more.home_metal() == 0
end

local function try_maker(builder, menu)
    if #menu.makers == 0 or crowded(0.7) or me.tick < maker_order_after then return false end
    -- They all stop at half energy, so with metal rare one too many does no harm.
    local rare = more.scarce() and num(me.energy) > num(me.energy_storage) * 0.7
    if makers_on < #makers and not rare then return false end
    if makers_on + 2 < #makers then return false end
    local spare = rare and math.max(overflow * 1.5, 60) or overflow * 1.1
    -- No use making metal that is already piling up.
    if metal_floating() then return false end
    local best, best_rate
    for index = 1, #menu.makers do
        local record = menu.makers[index]
        local use = field(record, "energyuse")
        if use <= spare and field(record, "buildcostmetal") <= num(me.metal) then
            local rate = field(record, "makesmetal") / use
            if best_rate == nil or rate > best_rate then best, best_rate = record, rate end
        end
    end
    if best == nil or not place_behind(builder, best) then return false end
    maker_order_after = me.tick + (rare and 5 or 10) * SECOND
    overflow = math.max(0, overflow - field(best, "energyuse"))
    return true
end

-- Factories that have made nothing for a while though there was plenty to
-- make it from: something stands in the way.
local stalled = {}   -- factory id -> seconds of that
local no_guard = {}  -- factory id -> tick until which nobody guards it
local function working_plants()
    local n = 0
    for id in pairs(plants) do
        if (stalled[id] or 0) < 100 and air_plants[id] == nil then n = n + 1 end
    end
    return n
end

-- What a soldier is worth in a fight for the metal it costs: health times
-- firepower over the square of the price, since twice as many units both last
-- twice as long and shoot twice as much. Reach counts too.
function more.value(record, heavy)
    local key = record.unitname
    if more.values[key] == nil then
        local power, range = 0, 0
        for slot = 1, 3 do
            local name = record["weapon" .. slot]
            local weapon = type(name) == "string" and name ~= "" and weapons[name] or nil
            if weapon ~= nil and weapon.paralyzer ~= true and weapon.toairweapon ~= true then
                local hit = weapon:damage()
                hit = type(hit) == "number" and hit or (hit and hit:tonumber() or 0)
                power = power + hit * math.max(1, field(weapon, "burst")) * SECOND / math.max(1, field(weapon, "reloadtime"))
                range = math.max(range, field(weapon, "range"))
            end
        end
        local price = field(record, "buildcostmetal") + field(record, "buildcostenergy") / 60 + 10
        more.values[key] = { field(record, "maxdamage") * power * (range / 200), price }
    end
    -- Small units are the most for the metal, and right for the opening. Later
    -- it is the factories' time that runs out, and small ones die to the guns
    -- before they are in reach: the price counts for less and less.
    return more.values[key][1] / more.values[key][2] ^ (2 - 1.8 * (heavy and math.max(0.8, more.grown()) or more.grown()))
end

-- How far the army has grown up, from 0 in the opening to 1.
function more.grown()
    if not hard() or waves < 2 then return 0 end
    if more.grown_tick ~= me.tick then
        more.grown_tick = me.tick
        more.grown_now = math.max(0, math.min(1, (metal_income() - 16) / 24 + (metal_floating() and 0.3 or 0)))
    end
    return more.grown_now
end

-- The best soldiers for the money, the better the more often, so that there is
-- still some variety.
function more.pick(list, heavy)
    local total, scores = 0, {}
    for index = 1, #list do
        -- CORE's cheap units hit softer than ARM's and its menu is closer in
        -- worth, so CORE has to stick to its best ones more strictly.
        local sharp = list[index].unitname:sub(1, 3) == "COR" and 4 or 2
        local score = role_of(list[index]) ~= "sky" and more.value(list[index], heavy) ^ sharp or 0
        scores[index] = score
        total = total + score
    end
    if total <= 0 then return nil end
    local roll = brain.random(1000) / 1000 * total
    for index = 1, #list do
        roll = roll - scores[index]
        if scores[index] > 0 and roll <= 0 then return list[index] end
    end
    return nil
end

local function plants_wanted()
    local most = hard() and 8 or (easy() and 2 or 4)
    -- A second factory costs as much as a dozen extractors, so the income comes
    -- first. A big stock of metal is as good as an income.
    local stock = rich_start and num(me.metal) / 800 or 0
    return math.min(most, 1 + math.floor(metal_income() / 9 + stock) + (more.extra or 0))
end

-- More room when a store stays full and holds only a few seconds of income.
local function try_store(builder, menu)
    if me.tick < store_order_after or counts.plant < 2 or crowded(0.7) then return false end
    local record
    local energy_room, metal_room = num(me.energy_storage), num(me.metal_storage)
    if menu.energy_store ~= nil and num(me.energy) > energy_room * 0.85
        and energy_room < energy_income() * 6 and num(me.metal) > metal_room * 0.4 then
        record = menu.energy_store
    elseif menu.metal_store ~= nil and num(me.metal) > metal_room * 0.85
        and metal_room < metal_income() * 60 and working_plants() >= plants_wanted() then
        record = menu.metal_store
    end
    if record == nil or field(record, "buildcostmetal") > num(me.metal) then return false end
    if not place_behind(builder, record) then return false end
    store_order_after = me.tick + 120 * SECOND
    return true
end

-- A new unit that stands on its factory's floor for a quarter of a minute cannot
-- get out, whatever the stores say.
more.floor = {}
function more.shut_in(id, plant)
    if not hard() then return false end
    local px, pz = at(plant)
    local found, who, back
    me:each_unit(function(unit)
        local record = unit.type
        if (found == nil or not back) and unit.id ~= id and unit.finished ~= false and record ~= nil and record.canmove == true
            and record.canfly ~= true and not structure(record) and not record.commander then
            local x, z = at(unit)
            if math.abs(x - px) < 40 and math.abs(z - pz) < 48 then found, who, back = unit.id, unit, z < pz - 12 end
        end
    end)
    local held = more.floor[id]
    if found == nil then more.floor[id] = nil return false end
    if held == nil or held.unit ~= found then more.floor[id] = { unit = found, tick = me.tick, back = back } return false end
    held.back = back
    if more.leaving[found] == nil and me.tick > held.tick then
        more.leaving[found] = { unit = who, x = math.floor(px), z = math.floor(pz), after = 0, till = me.tick + 20 * SECOND }
    end
    if DEBUG and me.tick - held.tick >= 15 * SECOND and me.tick % (30 * SECOND) < STEP then
        local parts = {}
        for dz = 32, 160, 32 do
            local row = ""
            for dx = -48, 48, 16 do
                local x, z = px + dx, pz + dz
                local mark = more.passable(math.floor(x / 16), math.floor(z / 16)) == 0 and "#" or (more.tree_near(x, z) and "t" or ".")
                me:each_unit(function(unit)
                    if unit.type ~= nil and unit.id ~= id then
                        local ux, uz = at(unit)
                        local r = structure(unit.type) and field(unit.type, "footprintx") * 8 or 10
                        if math.abs(ux - x) < r and math.abs(uz - z) < r then mark = structure(unit.type) and "B" or "u" end
                    end
                end)
                row = row .. mark
            end
            parts[#parts + 1] = row
        end
        local name, order = "?", "?"
        me:each_unit(function(unit) if unit.id == found then name = more.name(unit.type) order = tostring((unit:head_order())) end end)
        print("FLOOR " .. more.name(plant.type) .. " holds " .. name .. " " .. order .. " for " .. math.floor((me.tick - held.tick) / 30) .. " | " .. table.concat(parts, " "))
    end
    return me.tick - held.tick >= 15 * SECOND
end

-- The nearest one that can cut trees, the commander or a builder.
function more.hand_near(px, pz)
    local hand, hand_d
    local function ask(unit)
        if not alive(unit) or unit.type.canfly == true or unit.type.canreclamate ~= true then return end
        local x, z = at(unit)
        local d = distance2(x, z, px, pz)
        if d > 60 * 60 and d < 1500 * 1500 and (hand == nil or d < hand_d) then hand, hand_d = unit, d end
    end
    ask(commander)
    for _, unit in pairs(builders) do ask(unit) end
    return hand
end

-- A tree in a doorway is cut before anything is stuck behind it.
more.doors = {}
function more.mind_door(id, plant)
    if not hard() or me.tick < 300 * SECOND or me.tick < (more.doors[id] or 0) then return end
    more.door_tries = more.door_tries or {}
    local tries = more.door_tries[id] or 0
    more.doors[id] = me.tick + (tries >= 3 and 300 or 30) * SECOND
    local px, pz = at(plant)
    for dz = 56, 136, 16 do
        for dx = -24, 24, 16 do
            if more.tree_near(px + dx, pz + dz) then
                local hand = more.hand_near(px, pz)
                if hand ~= nil and more.clear_trees(hand, px - 32, pz + 48, px + 32, pz + 144, 12) > 0 then
                    busy_until[hand.id] = me.tick + 12 * SECOND
                    more.door_tries[id] = tries + 1
                    if DEBUG then print("keeps a doorway clear") end
                end
                return
            end
        end
    end
end

local function mind_plants()
    if me.tick % (5 * SECOND) >= STEP then return end
    local plenty = num(me.metal) > num(me.metal_storage) * 0.4 and num(me.energy) > num(me.energy_storage) * 0.25
    for id, plant in pairs(plants) do
        if alive(plant) and air_plants[id] == nil then more.mind_door(id, plant) end
        if alive(plant) and air_plants[id] == nil and (more.shut_in(id, plant)
            -- A dear unit takes minutes.
            or (plenty and (not hard() or (more.basic[more.name(plant.type)] ~= nil)))) then
            stalled[id] = (stalled[id] or 0) + 5
            if stalled[id] % 40 == 0 then
                if hard() then
                    local px, pz = at(plant)
                    local hand = more.hand_near(px, pz)
                    -- What we built there ourselves comes down first.
                    local block = more.in_doorway(px, pz)
                    local floor = more.floor[id]
                    if hand ~= nil and floor ~= nil and me.tick - floor.tick > 120 * SECOND
                        and more.basic[more.name(plant.type)] ~= nil and counts.plant > 1 then
                        -- No way out at all: the metal back, and another elsewhere.
                        bad_sites[#bad_sites + 1] = { x = px, z = pz, till = me.tick + 1200 * SECOND }
                        block = plant
                        if DEBUG then print("scraps a shut factory") end
                    end
                    if hand ~= nil and block ~= nil and (block == plant or field(block.type, "buildcostmetal") <= 800) and hand:reclaim(block) == true then
                        busy_until[hand.id] = me.tick + (block == plant and 75 or 25) * SECOND
                        helping[hand.id] = nil
                        if DEBUG then print("takes down " .. more.name(block.type) .. " in a doorway") end
                    elseif hand ~= nil then more.clear_door(hand, px, pz) end
                end
                -- Everybody off the floor and out of the doorway.
                no_guard[id] = me.tick + 40 * SECOND
                local px, pz = at(plant)
                local side = stalled[id] % 80 == 0 and 260 or -260
                me:each_unit(function(unit)
                    if unit.finished ~= false and unit.type ~= nil and unit.type.canmove == true
                        and not structure(unit.type) then -- factories count as movers too
                        local x, z = at(unit)
                        if math.abs(x - px) < 100 and z > pz - 90 and z < pz + 220 then
                            unit:move({ x = math.floor(px + side), z = math.floor(pz + 300) })
                            busy_until[unit.id] = me.tick + 8 * SECOND
                            helping[unit.id] = nil
                        end
                    end
                end)
            end
            if DEBUG and stalled[id] == 100 then print("JAMMED " .. tostring(plant.type_name)) end
        end
    end
end

-- Factories stand at the back of the base, well apart, with the guns between
-- them and the enemy. Many a base lies against the edge of the map or a cliff:
-- where the back has no room they go beside the middle, and in front last.
-- The first factory decides the game: near the start, with ground before its door
-- that leads somewhere, and no deposit under it or in its lane. It is looked for
-- ring by ring, a few places a step, while the first solar plants go up: all at
-- once it takes more than a brain may think in a turn, and it stands still.
more.search = nil
function more.clear_of_metal(px, pz)
    for index = 1, #spots do
        local spot = spots[index]
        local dx, dz = math.abs(spot.x - px), spot.z - pz
        if dx < 104 and dz > -100 and dz < 260 then return false end
    end
    return true
end

function more.start_search(builder, record, far)
    local menu = builder_menu(builder.type)
    more.search = { builder = builder, record = record, probe = menu.energy[1] or menu.mex, far = far,
        till = me.tick + 90 * SECOND, ring = 0, at = 0, good = {}, poor = {}, done = false }
end

function more.go_on_searching()
    local search = more.search
    if search == nil or search.done then return end
    if not alive(search.builder) then more.search = nil return end
    for _ = 1, 10 do
        local steps = math.max(1, math.floor(search.ring / 14))
        if search.at >= steps then
            search.ring, search.at = search.ring + 75, 0
            steps = math.max(1, math.floor(search.ring / 14))
        end
        if search.ring > search.far or #search.good >= 4 or (#search.good > 0 and search.ring > (search.wide and 1200 or 600)) then
            search.done = true
            return
        end
        local turn = search.at / steps * 2 * math.pi
        search.at = search.at + 1
        local x = math.floor(base.x + math.cos(turn) * search.ring)
        local z = math.floor(base.z + math.sin(turn) * search.ring)
        if x > 64 and z > 64 and not near_yard(x, z, 215) and not is_bad_site(x, z)
            and (search.ring < 1100 or (more.ours(x, z, 0.7) and not more.danger(x, z))) then
            local _, _, px, pz = brain.place(search.record, { x = x, z = z }, 40, 0)
            if px ~= nil then
                px, pz = math.floor(num(px)), math.floor(num(pz))
                if not covers_metal(search.record, px, pz) and door_open(search.record, px, pz, true, search.probe)
                    and not in_a_pass(px, pz) and more.can_walk(search.builder, px, pz) then
                    -- A deposit in its lane is lost for the whole game.
                    local clear, wide = more.clear_of_metal(px, pz), door_open(search.record, px, pz, false, search.probe)
                    local list = clear and wide and search.good or search.poor
                    list[#list + 1] = { x = px, z = pz, d = search.ring + (clear and 0 or 350) + (wide and 0 or 200) }
                end
            end
        end
    end
end

-- Whether nothing of ours stands, or is about to, before a door at this place.
function more.in_doorway(x, z)
    -- Asked for every place that is tried: the buildings are listed once a tick.
    if more.standing_tick ~= me.tick then
        local list = {}
        me:each_unit(function(unit)
            local record = unit.type
            if record ~= nil and structure(record) and not is_plant(record) then
                local ux, uz = at(unit)
                list[#list + 1] = { ux, uz, 40 + field(record, "footprintx") * 8, unit }
            end
        end)
        more.standing, more.standing_tick = list, me.tick
    end
    for index = 1, #more.standing do
        local it = more.standing[index]
        local dz = it[2] - z
        if dz > 40 and dz < 176 and math.abs(it[1] - x) < it[3] then return it[4] end
    end
    return nil
end

function more.doorway_free(x, z)
    return more.in_doorway(x, z) == nil
end

-- The nearest of the places found that is still free.
function more.use_search(builder, record)
    local search = more.search
    if search == nil then return false end
    local list = {}
    for _, found in ipairs({ search.good, search.poor }) do
        for index = 1, #found do list[#list + 1] = found[index] end
    end
    table.sort(list, function(a, b)
        if a.d ~= b.d then return a.d < b.d end
        if a.x ~= b.x then return a.x < b.x end
        return a.z < b.z
    end)
    local stays = more.second(builder)
    for index = 1, math.min(#list, 12) do
        local _, _, px, pz = brain.place(record, { x = list[index].x, z = list[index].z }, 32, 0)
        -- Much may have been built since it was found: the way out is looked at again.
        if px ~= nil and (not stays or more.homely(num(px), num(pz))) and not near_yard(num(px), num(pz), 215) and not covers_metal(record, num(px), num(pz))
            and more.doorway_free(num(px), num(pz)) and door_open(record, num(px), num(pz), true, search.probe)
            and builder:build(record, { x = px, z = pz }, 0) == true then
            more.search = nil
            return true, num(px), num(pz)
        end
    end
    return false
end

-- Room to the sides of the base and behind it, for what does not fit in the
-- middle. Never ahead: that sends builders into the enemy's fire. Nil when
-- there is none, or while the base is being shot at.
more.wide_turn = 0
function more.wide_place()
    if not hard() or air_war or more.hits_at_home() > 2 then return nil end
    local far = math.max(math.sqrt(distance2(base.x, base.z, enemy_base.x, enemy_base.z)), 1)
    local ux, uz = (enemy_base.x - base.x) / far, (enemy_base.z - base.z) / far
    for _ = 1, 8 do
        more.wide_turn = more.wide_turn % 8 + 1
        local side = (more.wide_turn % 2 == 0 and 1 or -1) * (more.wide_turn <= 4 and 700 or 1050)
        local ahead = more.wide_turn % 4 < 2 and 0 or -350
        local x, z = base.x + ux * ahead - uz * side, base.z + uz * ahead + ux * side
        if x > 150 and z > 150 and x < num(game.map.world_width) - 150 and z < num(game.map.world_height) - 150
            and more.ours(x, z, 0.7) and not more.danger(x, z) then
            return math.floor(x), math.floor(z)
        end
    end
    return nil
end

local function place_at_back(builder, record, gap)
    if hard() and counts.plant >= 4 then
        local x, z = more.wide_place()
        if x ~= nil then
            local ok, px, pz = place(builder, record, x, z, 300, gap)
            if ok then return ok, px, pz end
        end
    end
    local far = math.max(math.sqrt(distance2(base.x, base.z, rally.x, rally.z)), 1)
    for _, along in ipairs({ -240, 0, 240 }) do
        local ok, px, pz = place(builder, record, base.x + (rally.x - base.x) / far * along,
            base.z + (rally.z - base.z) / far * along, 420, gap)
        if ok then return ok, px, pz end
    end
    return false
end

-- Factories of the first level, by kind, standing or on the way up.
more.basic = { ARMVP = "vehicle", CORVP = "vehicle", ARMLAB = "kbot", CORLAB = "kbot" }
function more.basics()
    local n = { vehicle = 0, kbot = 0 }
    for _, list in ipairs({ plants, more.going_up() }) do
        for _, unit in pairs(list) do
            local kind = alive(unit) and more.basic[more.name(unit.type)] or nil
            if kind ~= nil then n[kind] = n[kind] + 1 end
        end
    end
    return n
end

-- Which of them comes next: a vehicle plant, a kbot lab and so on in turn,
-- vehicles first. The dear factories have their own rule.
function more.next_plant(menu, asked)
    local n = more.basics()
    local want = n.vehicle <= n.kbot and "vehicle" or "kbot"
    if n.kbot >= 2 and n.vehicle < 4 then want = "vehicle" end
    want = asked or want
    local other
    for index = 1, #menu.plants do
        local record = menu.plants[index]
        local kind = more.basic[more.name(record)]
        if kind == want then return record end
        if kind ~= nil and asked == nil then other = record end
    end
    return other
end

local function try_plant(builder, menu, kind)
    if #menu.plants == 0 or (more.no_room or 0) > me.tick then return false end
    -- Three and two of the first level are enough until there is a second.
    if hard() and kind == nil and not air_war and me.tick > 720 * SECOND and me.tick < 1800 * SECOND and not more.second_level() then
        local n = more.basics()
        if n.vehicle >= 3 and n.kbot >= 2 then
            return builder ~= commander and more.try_advanced ~= nil and more.try_advanced(builder, menu)
        end
    end
    -- A few at a time, with others helping, beats many half-built ones.
    if plant_orders_now() >= 1 + math.floor(counts.builder / 5) then return false end
    if working_plants() + plant_orders_now() >= plants_wanted() and not (metal_floating() and working_plants() + plant_orders_now() < 10 and hard()) then
        return false
    end
    local first = builder == commander and counts.plant == 0 and hard() and not air_war
    -- A kind of factory not owned yet comes first; the dearest of those is the
    -- one whose units are strongest.
    local best, best_score
    local planned = hard() and not air_war and more.next_plant(menu, kind) or nil
    if planned == nil and kind ~= nil then return false end
    if planned ~= nil and field(planned, "buildcostmetal") > num(me.metal) + metal_income() * 120 then return false end
    for index = 1, planned == nil and #menu.plants or 0 do
        local record = menu.plants[index]
        local owned = me:unit_count_of(record) or 0
        local cost = field(record, "buildcostmetal")
        if cost <= num(me.metal) + metal_income() * 120 then
            local score = (owned == 0 and 100000 or 0) + (counts.plant == 0 and -cost or cost) - owned * 2000
            if first and (more.name(record) == "ARMVP" or more.name(record) == "CORVP") then
                best = record
                break
            end
            if best_score == nil or score > best_score then best, best_score = record, score end
        end
    end
    best = planned or best
    if best == nil then return false end
    local ok, px, pz
    if first then
        local x, z = at(builder)
        ok, px, pz = more.use_search(builder, best)
        if not ok then ok, px, pz = place(builder, best, x, z, 192, 330, true, true) end
    elseif hard() and builder == commander and count_of(builders) > 0 then
        -- Later ones only if they fit beside the commander. The builders can
        -- put up the rest.
        local x, z = at(builder)
        if distance2(x, z, base.x, base.z) > 700 * 700 then return false end
        ok, px, pz = place(builder, best, x, z, 300, 300, nil, true)
        if not ok and not metal_floating() then return false end
    end
    -- A place looked for in good time comes before one hit upon by chance.
    if not ok and not first and hard() and not air_war and counts.plant < 4 and more.basic[more.name(best)] ~= nil then
        ok, px, pz = more.use_search(builder, best)
    end
    if not ok then ok, px, pz = place_at_back(builder, best, 330) end
    if ok then
        if DEBUG then print(string.format("plant order %s by %s at %.0f,%.0f metal %.0f", tostring(best.unitname), tostring(builder.type_name), px, pz, num(me.metal))) end
        yards[#yards + 1] = { x = px, z = pz, tick = me.tick, by = builder.id }
        if hard() then more.clear_door(builder, px, pz) end
        return true
    end
    -- No room found anywhere it looked: the next builder need not look at once.
    if hard() and counts.plant > 0 then more.no_room = me.tick + 6 * SECOND end
    return false
end

-- The first advanced factory, once the income carries it. Its builders are
-- the ones that make the better extractors.
local advanced_after = 0
-- Whether an advanced factory stands.
function more.second_level()
    if more.level_two then return true end
    for _, plant in pairs(plants) do
        if alive(plant) and more.basic[more.name(plant.type)] == nil and field(plant.type, "buildcostmetal") > 1500 then more.level_two = true end
    end
    return more.level_two == true
end

-- Shots taken near the middle of the base; what happens to an extractor far
-- out is no reason to put off the advanced factory.
function more.hits_at_home()
    local n = 0
    for index = 1, #hits do
        if distance2(hits[index].x, hits[index].z, base.x, base.z) < 900 * 900 then n = n + 1 end
    end
    return n
end

local function try_advanced(builder, menu)
    if easy() or me.tick < advanced_after then return false end
    if hard() then
        -- Two of each first, and never with the enemy at the gates.
        local n = more.basics()
        -- A full store means the first level cannot use it all: that is what the
        -- second is for, whatever the army looks like at the moment.
        local spare = num(me.metal) > num(me.metal_storage) * 0.8 and me.tick > 840 * SECOND and n.vehicle + n.kbot >= 3
        if metal_income() < 18 or energy_income() < 250 or more.hits_at_home() > (spare and 5 or 2) then return false end
        if not spare and (n.vehicle < 2 or n.kbot < 2 or count_of(army) + count_of(reserve) < 8) then return false end
    elseif counts.plant < 3 or metal_income() < 30
        or energy_income() < 400 or count_of(army) + count_of(reserve) < 20 then return false end
    local best
    for index = 1, #menu.plants do
        local record = menu.plants[index]
        local made = plant_menu(record).constructors[1]
        local mine = made ~= nil and builder_menu(made).mex or nil
        if mine ~= nil and mine_rate ~= nil and field(mine, "extractsmetal") >= mine_rate * 2 then
            -- It takes one a minute or two over a heavy tank, however much metal
            -- there is: with some to spare there is a second and a third.
            local most = 1
            if hard() and (more.name(record) == "ARMAVP" or more.name(record) == "CORAVP") and more.has_fusion()
                and num(me.metal) > num(me.metal_storage) * 0.35 then
                most = metal_income() >= 42 and 3 or metal_income() >= 30 and 2 or 1
            end
            if (me:unit_count_of(record) or 0) >= most then return false end
            best = record
        end
    end
    if best == nil then return false end
    advanced_after = me.tick + 150 * SECOND
    local ok, px, pz = place_at_back(builder, best, 330)
    if not ok and hard() then
        ok, px, pz = more.use_search(builder, best)
        if not ok then advanced_after = me.tick + 20 * SECOND end
    end
    if ok then
        if DEBUG then print("advanced factory order " .. tostring(best.unitname)) end
        yards[#yards + 1] = { x = px, z = pz, tick = me.tick, by = builder.id }
    end
    return ok
end

local function air_plants_wanted()
    if air_war or easy() then return 0 end
    local income = metal_income()
    -- An army on the ground comes first: aircraft bought too early lose games.
    if counts.plant < 2 or income < (hard() and 14 or 16) or waves == 0 then return 0 end
    return (hard() and income >= 40) and 2 or 1
end

local air_order_after = 0

-- Only a constructor with the right build list can start an advanced air yard.
function more.yards()
    local n = 0
    for _, plant in pairs(plants) do
        if alive(plant) and plant_menu(plant.type).fighter then n = n + 1 end
    end
    return n
end

function more.air_yard(record)
    for _, built in ipairs(game.build_list(record) or {}) do
        if structure(built) and built.builder == true and plant_menu(built).fighter then return built end
    end
end

function more.air_ready()
    return metal_income() >= 20 and energy_income() >= 300 and num(me.energy) >= num(me.energy_storage) * 0.4
end

local function try_air_plant(builder, menu)
    if more.air and hard() and more.yards() > 0 then return false end
    if #menu.air_plants == 0 or count_of(air_plants) >= air_plants_wanted() then return false end
    if me.tick < air_order_after then return false end
    local best, best_cost
    for index = 1, #menu.air_plants do
        local record = menu.air_plants[index]
        local cost = field(record, "buildcostmetal")
        if cost <= num(me.metal) + metal_income() * 120 and (best == nil or cost > best_cost) then best, best_cost = record, cost end
    end
    if best == nil then return false end
    -- Aircraft fly out over everything, so their factory stands at the back.
    local ok, px, pz = place_at_back(builder, best, 250)
    if ok then
        air_order_after = me.tick + 90 * SECOND
        if DEBUG then print("air plant order " .. tostring(best.unitname)) end
        yards[#yards + 1] = { x = px, z = pz, tick = me.tick, by = builder.id }
    end
    return ok
end

-- Guns are paid for out of a share of all the metal made, so that they go up
-- steadily and never at the cost of the whole army. Being shot at adds to it.
-- It starts with a little, so that the first gun does not come too late.
local gun_metal = 120
local gun_orders = {}   -- builder id -> the order it is on
local enemy_aircraft = 0

local function mind_guns()
    local share = hard() and 0.08 or (easy() and 0.05 or 0.07)
    if counts.plant > 0 then
        -- There is always room for a gun now, so the budget has to say no.
        if hard() then share = share * 0.65 end
        gun_metal = math.min(gun_metal + metal_income() * share * STEP / SECOND, 300 + metal_income() * 60)
    end
    for index = #hits, 1, -1 do
        if hits[index].till < me.tick then table.remove(hits, index) end
    end
    for id, order in pairs(gun_orders) do
        if order.till < me.tick then
            -- It was never finished: the metal is there for another, elsewhere.
            gun_metal = gun_metal + order.cost
            bad_sites[#bad_sites + 1] = { x = order.x, z = order.z, till = me.tick + 240 * SECOND }
            gun_orders[id] = nil
        end
    end
    -- Nor does a gun go up when its builder has turned to something else.
    for id, order in pairs(gun_orders) do
        local builder = builders[id] or (commander ~= nil and commander.id == id and commander or nil)
        if not alive(builder) then order.till = 0
        elseif me.tick - order.tick > 10 * SECOND and free(builder) then order.till = math.min(order.till, me.tick) end
    end
    if me.tick % (20 * SECOND) < STEP then
        local seen = 0
        game.units:each(function(unit)
            if unit.alive == true and unit.owner ~= me.player and unit.type ~= nil
                and unit.type.canfly == true and unit.type.canattack == true then seen = seen + 1 end
        end)
        enemy_aircraft = seen
    end
end

-- Guns of a kind that cover a point, those on order among them.
local function guns_near(x, z, reach, kind)
    local n = 0
    for _, gun in pairs(guns) do
        if gun.kind == kind and distance2(x, z, gun.x, gun.z) < reach * reach then n = n + 1 end
    end
    for _, gun in pairs(gun_orders) do
        if gun.kind == kind and distance2(x, z, gun.x, gun.z) < reach * reach then n = n + 1 end
    end
    return n
end

local function guns_of(kind)
    local n = 0
    for _, gun in pairs(guns) do if gun.kind == kind then n = n + 1 end end
    for _, gun in pairs(gun_orders) do if gun.kind == kind then n = n + 1 end end
    return n
end

-- The dearest gun of a kind that the income can carry, or the cheapest one.
-- The big guns cost as much as a small army. On Hard they wait for the first
-- fusion plant; until then the cheap missile towers and lasers hold the line.
function more.can_afford_gun(record)
    return not hard() or gun_kind(record) ~= "ground" or field(record, "buildcostmetal") <= 500 or more.has_fusion()
end

local function choose_gun(menu, kind)
    local ceiling = math.max(300, metal_income() * 45)
    local best, cheapest
    for index = 1, #menu.defences do
        local record = menu.defences[index]
        if gun_kind(record) == kind and not more.long_guns[more.name(record)] and not (hard() and more.beam_guns[more.name(record)]) then
            local cost = field(record, "buildcostmetal")
            if cheapest == nil or cost < field(cheapest, "buildcostmetal") then cheapest = record end
            if cost <= ceiling and more.can_afford_gun(record) and (best == nil or cost > field(best, "buildcostmetal")) then best = record end
        end
    end
    return best or cheapest
end

-- Where the next gun is needed most: the thing worth keeping that has the
-- fewest guns by it, those shot at lately and those nearest the enemy first.
local function gun_post(builder, kind, reach)
    local stays = more.second(builder)
    local bx, bz = at(builder)
    local whole = math.max(distance2(base.x, base.z, enemy_base.x, enemy_base.z), 1)
    local best, best_score
    local function consider(x, z, worth)
        if distance2(bx, bz, x, z) > reach * reach or (stays and not more.homely(x, z)) then return end
        local score = worth - 3 * guns_near(x, z, 380, kind)
        for index = 1, #hits do
            if distance2(x, z, hits[index].x, hits[index].z) < 500 * 500 then score = score + 2 break end
        end
        score = score - 2 * math.min(1.5, math.sqrt(distance2(x, z, enemy_base.x, enemy_base.z) / whole))
        score = score - math.sqrt(distance2(bx, bz, x, z)) / 1500
        for index = 1, #lost_guns do
            if lost_guns[index].till > me.tick and distance2(x, z, lost_guns[index].x, lost_guns[index].z) < 420 * 420 then score = score - 2 end
        end
        if best_score == nil or score > best_score then best, best_score = { x = x, z = z }, score end
    end
    consider(base.x, base.z, 5)
    for _, plant in pairs(plants) do
        if alive(plant) then
            local x, z = at(plant)
            consider(x, z, 4)
        end
    end
    if kind == "ground" then
        for index = 1, #spots do
            if spots[index].held ~= nil then consider(spots[index].x, spots[index].z, 3.5) end
        end
    end
    return best
end

-- The front line comes before every other gun: at each place a missile tower
-- (it hits ground and sky alike, and is cheap) and a light laser behind it.
more.guns_near = guns_near

-- The cheapest missile tower somewhere round a place.
function more.tower(builder, menu, x, z, radius)
    local record
    for index = 1, #menu.defences do
        local gun = menu.defences[index]
        if gun_kind(gun) == "air" and (record == nil
            or field(gun, "buildcostmetal") < field(record, "buildcostmetal")) then record = gun end
    end
    if record == nil or num(me.metal) < field(record, "buildcostmetal") * 0.5 then return false end
    local ok, px, pz = place(builder, record, x, z, radius, 110, true)
    if not ok then return false end
    gun_orders[builder.id] = { x = px, z = pz, kind = "air", cost = 0, tick = me.tick, till = me.tick + 120 * SECOND }
    if DEBUG then print(string.format("tower %s at %.0f,%.0f", more.name(record), px, pz)) end
    return true
end

-- From the second level on aircraft come round the front, so a few towers go up
-- here and there behind the base.
more.rear_after = 0
function more.try_rear(builder, menu)
    if not hard() or #menu.defences == 0 or me.tick < more.rear_after or more.points == nil or #more.points == 0
        or not more.second_level() or crowded(0.8) then return false end
    local most = math.min(8, 3 + math.floor(metal_income() / 15) + math.floor(enemy_aircraft / 4))
    if (more.rear or 0) >= most or metal_income() < 20 then return false end
    local point = more.points[brain.random(math.min(#more.points, 160))]
    more.rear_after = me.tick + 10 * SECOND
    if not more.packed(menu.defences[1], point.x, point.z) or more.guns_near(point.x, point.z, 260, "air") > 0 then return false end
    if not more.tower(builder, menu, point.x, point.z, 120) then return false end
    more.rear, more.rear_after = (more.rear or 0) + 1, me.tick + 30 * SECOND
    return true
end

-- The line moves up as it holds and back when it is losing. All posts go together;
-- the guns left behind by a step forward are a second line to fall back on.
more.front_after, more.front_steps = 0, 0
function more.shift_front(way)
    local length = math.sqrt(distance2(base.x, base.z, enemy_base.x, enemy_base.z))
    local out = math.sqrt(distance2(base.x, base.z, front[1].x, front[1].z)) + way * 250
    if out > math.min(length * 0.5, 2600) or out < 400 then return false end
    local ux, uz = (enemy_base.x - base.x) / length, (enemy_base.z - base.z) / length
    for index = 1, #front do
        local side = (index == 1 and 0 or (index == 2 and -120 or 120)) * way
        local x = front[index].x + ux * 250 * way - uz * side
        local z = front[index].z + uz * 250 * way + ux * side
        front[index].x = math.floor(math.max(64, math.min(num(game.map.world_width) - 64, x)))
        front[index].z = math.floor(math.max(64, math.min(num(game.map.world_height) - 64, z)))
        front[index].shut = 0
    end
    more.front_steps = more.front_steps + way
    if DEBUG then print("front " .. (way > 0 and "forward" or "back") .. ", now " .. math.floor(out) .. " out") end
    return true
end

function more.mind_front()
    if not hard() or air_war or #front == 0 or me.tick < more.front_after then return end
    more.front_after = me.tick + 5 * SECOND
    -- Losing: two guns of the line gone within a minute and a half, or fighting
    -- in the middle of the base.
    local lost = 0
    for index = 1, #lost_guns do
        local gun = lost_guns[index]
        if gun.till - me.tick > 150 * SECOND then
            for post = 1, #front do
                if distance2(gun.x, gun.z, front[post].x, front[post].z) < 420 * 420 then
                    lost = lost + 1
                    break
                end
            end
        end
    end
    if lost >= 2 or more.hits_at_home() > 8 then
        if more.shift_front(-1) then
            for _, unit in pairs(reserve) do
                if alive(unit) then more.muster(unit) end
            end
        end
        more.front_after = me.tick + 60 * SECOND
        return
    end
    if waves < 1 or lost > 0 or more.hits_at_home() > 2
        or count_of(reserve) + count_of(guards) + count_of(army) < 10 + math.max(0, more.front_steps) * 3 then return end
    for index = 1, #front do
        local post = front[index]
        if guns_near(post.x, post.z, 280, "air") + guns_near(post.x, post.z, 280, "ground") == 0 and post.shut <= me.tick then return end
    end
    if more.shift_front(1) then more.front_after = me.tick + 60 * SECOND end
end

-- One builder belongs to the front line. It repairs the guns and the waiting wave
-- and clears up the wrecks there, goes in behind an attack to take the metal of
-- what falls, and comes back when the attack fades or something armed gets close.
more.medic = { after = 0, flee = 0, till = 0, sent = 0, wave = 0, barred = {} }
function more.is_medic(id)
    local unit = more.medic.unit
    return unit ~= nil and unit.id == id and alive(unit)
end

function more.pick_medic()
    local medic = more.medic
    if not hard() or air_war or #front == 0 or alive(medic.unit) then return end
    if medic.unit ~= nil then medic.unit, medic.after = nil, me.tick + 45 * SECOND end
    -- Before twelve minutes every builder is worth more at home.
    if me.tick < 720 * SECOND or me.tick < medic.after or waves < 1 or counts.builder < 4 then return end
    -- A vehicle if there is one, a cheap one before a dear one, then the nearest.
    local function walks(unit) return string.find(string.upper(tostring(unit.type.movementclass)), "KBOT", 1, true) ~= nil end
    local wheels = false
    for id, unit in pairs(builders) do
        if alive(unit) and unit.type.canfly ~= true and unit.type.canreclamate == true and not walks(unit) and not more.second(unit)
            and (medic.barred[id] or 0) <= me.tick then wheels = true end
    end
    local best, best_score
    for id, unit in pairs(builders) do
        if alive(unit) and unit.type.canfly ~= true and unit.type.canreclamate == true
            and not (wheels and walks(unit)) and not more.second(unit) and more.settlers[id] == nil and (medic.barred[id] or 0) <= me.tick and free(unit) then
            local x, z = at(unit)
            local score = math.sqrt(distance2(x, z, front[1].x, front[1].z)) + field(unit.type, "buildcostmetal") * 5
            if best == nil or score < best_score then best, best_score = unit, score end
        end
    end
    if best == nil then return end
    medic.unit, medic.flee, medic.till, medic.wreck, medic.walks = best, 0, 0, nil, nil
    -- It is no longer lending a hand: left marked so, it would count as free always.
    helping[best.id], busy_until[best.id], medic.seen = nil, nil, nil
    if DEBUG then print("medic " .. tostring(best.type_name) .. " " .. tostring(best.type.movementclass)) end
end

-- Where it belongs just now: behind the soldiers of an attack that is going
-- well, or else a little behind the front line. True in the first case.
function more.medic_post()
    local medic = more.medic
    if medic.wave ~= waves then medic.wave, medic.sent = waves, count_of(army) end
    if me.tick - last_wave < 120 * SECOND and count_of(army) >= math.max(3, medic.sent * 0.4) then
        local n, sx, sz = 0, 0, 0
        for _, unit in pairs(army) do
            if alive(unit) then
                local x, z = at(unit)
                n, sx, sz = n + 1, sx + x, sz + z
            end
        end
        local near, near_d
        for _, unit in pairs(army) do
            if alive(unit) then
                local x, z = at(unit)
                local d = distance2(x, z, sx / n, sz / n)
                if near == nil or d < near_d then near, near_d = unit, d end
            end
        end
        if near ~= nil then
            local x, z = at(near)
            local far = math.max(math.sqrt(distance2(x, z, base.x, base.z)), 1)
            local back = math.min(300 / far, 1)
            return math.floor(x + (base.x - x) * back), math.floor(z + (base.z - z) * back), true
        end
    end
    return math.floor(front[1].x + (base.x - front[1].x) * 0.15), math.floor(front[1].z + (base.z - front[1].z) * 0.15), false
end

function more.work_medic(unit)
    local medic = more.medic
    if me.tick < medic.flee or #front == 0 then return end
    local x, z = at(unit)
    local px, pz, out = more.medic_post()
    -- One that is far from its post and gets nowhere is shut in: another takes over.
    local seen = medic.seen
    if seen == nil or distance2(x, z, seen.x, seen.z) > 60 * 60 or medic.wreck ~= nil
        or distance2(x, z, px, pz) < 600 * 600 then medic.seen = { x = x, z = z, tick = me.tick }
    elseif me.tick - seen.tick > 40 * SECOND then
        medic.barred[unit.id] = me.tick + 300 * SECOND
        medic.unit, medic.seen = nil, nil
        if DEBUG then print("medic shut in") end
        unit:stop()
        return
    end
    -- More of them than of us close by: back behind the guns, or on to the base.
    local foes, near, d = more.threat(x, z, 600)
    if foes > 0 and (d < 280 or foes > more.friends(x, z, 500)) then
        local hx = math.floor(front[1].x + (base.x - front[1].x) * 0.3)
        local hz = math.floor(front[1].z + (base.z - front[1].z) * 0.3)
        if distance2(x, z, base.x, base.z) < distance2(hx, hz, base.x, base.z) then hx, hz = math.floor(base.x), math.floor(base.z) end
        unit:move({ x = hx, z = hz })
        medic.flee, medic.wreck, medic.till, medic.walks = me.tick + 6 * SECOND, nil, 0, nil
        return
    end
    -- At work on a wreck: until it is done, or takes too long.
    if medic.wreck ~= nil then
        if not free(unit) and me.tick < medic.till then return end
        if free(unit) and me.tick - medic.began > 2 * SECOND then medic.done = (medic.done or 0) + 1 end
        if DEBUG then print("medic wreck over, free " .. tostring(free(unit)) .. " after " .. me.tick - medic.began .. " " .. tostring(medic.result) .. " metal " .. math.floor(num(me.metal))) end
        medic.wreck.till, medic.wreck, medic.result = 0, nil, nil
    end
    if num(me.metal) < num(me.metal_storage) * 0.9 then
        local best, best_score
        for index = #wrecks, 1, -1 do
            local wreck = wrecks[index]
            if wreck.till <= me.tick then table.remove(wrecks, index)
            elseif wreck.retry <= me.tick
                and math.min(distance2(px, pz, wreck.x, wreck.z), distance2(x, z, wreck.x, wreck.z)) < 800 * 800
                and distance2(x, z, wreck.x, wreck.z) < 1800 * 1800
                and more.threat(wreck.x, wreck.z, 450) == 0 and not more.danger(wreck.x, wreck.z) then
                local score = wreck.metal / (math.sqrt(distance2(x, z, wreck.x, wreck.z)) + 150)
                if best == nil or score > best_score then best, best_score = wreck, score end
            end
        end
        if DEBUG and best == nil and #wrecks > 0 and me.tick % 300 < STEP then
            local far, hot = 0, 0
            for index = 1, #wrecks do
                local wreck = wrecks[index]
                if math.min(distance2(px, pz, wreck.x, wreck.z), distance2(x, z, wreck.x, wreck.z)) >= 800 * 800 then far = far + 1
                elseif more.danger(wreck.x, wreck.z) or more.threat(wreck.x, wreck.z, 450) > 0 then hot = hot + 1 end
            end
            print("medic leaves " .. #wrecks .. " wrecks, far " .. far .. " hot " .. hot)
        end
        if best ~= nil and unit:reclaim({ x = math.floor(best.x), z = math.floor(best.z) }) == true then
            best.retry = me.tick + 60 * SECOND
            medic.wreck, medic.began, medic.till, medic.walks = best, me.tick, me.tick + 20 * SECOND + math.floor(math.sqrt(distance2(x, z, best.x, best.z))), nil
            if DEBUG then print(string.format("medic goes for %d at %.0f,%.0f from %.0f,%.0f", best.metal, best.x, best.z, x, z)) end
            return
        end
    end
    -- Nothing to clear up. On patrol a builder repairs what it passes. It is only
    -- ordered again when its post has moved.
    local walks = medic.walks
    if walks ~= nil and not free(unit) and me.tick - walks.tick < 60 * SECOND
        and distance2(px, pz, walks.x, walks.z) < 250 * 250 then return end
    if out then
        unit:move({ x = px, z = pz })
    else
        local a, b = front[2] or front[1], front[3] or front[1]
        local function behind(post)
            return { x = math.floor(post.x + (base.x - post.x) * 0.1), z = math.floor(post.z + (base.z - post.z) * 0.1) }
        end
        unit:patrol({ x = px, z = pz })
        unit:patrol(behind(a), true)
        unit:patrol(behind(b), true)
    end
    medic.walks = { x = px, z = pz, tick = me.tick }
end

local function try_front(builder, menu, reach)
    if menu.second and hard() then return false end
    local bx, bz = at(builder)
    local places = easy() and 1 or #front
    -- One at a time up there, beside the one that repairs and picks up scrap.
    if hard() and me.tick > 600 * SECOND then
        for id, order in pairs(gun_orders) do
            if order.front and id ~= builder.id then return false end
        end
    end
    -- Missile towers are the cheapest guns there are and reach the furthest, at
    -- the ground as well as the sky. One at each post first, then up to three.
    local income = metal_income()
    local rows = { { "air", 1 }, { "ground", 1 } }
    if hard() and income >= 12 then rows = { { "air", 1 }, { "air", 2 }, { "ground", 1 } } end
    if hard() and income >= 20 then rows[#rows + 1] = { "air", 3 } end
    for _, row in ipairs(rows) do
        local kind, wanted = row[1], row[2]
        -- The lasers can wait until there are two factories.
        if kind == "ground" and counts.plant < 2 then return false end
        for index = 1, math.min(places, #front) do
            local post = front[index]
            if post.shut <= me.tick and guns_near(post.x, post.z, wanted > 1 and 280 or 210, kind) < wanted
                and distance2(bx, bz, post.x, post.z) < (reach + (reach < 500 and 0 or 400)) ^ 2 then
                local record
                for other = 1, #menu.defences do
                    local gun = menu.defences[other]
                    if gun_kind(gun) == kind and (record == nil
                        or field(gun, "buildcostmetal") < field(record, "buildcostmetal")) then record = gun end
                end
                if record ~= nil then
                    local cost = field(record, "buildcostmetal")
                    if gun_metal < cost then return false end
                    local ok, px, pz = place(builder, record, post.x, post.z, wanted > 1 and 200 or 130, wanted > 1 and 70 or 110, true)
                    if ok then
                        gun_metal = gun_metal - cost
                        gun_orders[builder.id] = { x = px, z = pz, kind = kind, cost = cost, front = true, tick = me.tick, till = me.tick + 120 * SECOND }
                        if DEBUG then print(string.format("gun order %s at %.0f,%.0f front", tostring(record.unitname), px, pz)) end
                        return true
                    end
                    post.shut = me.tick + 60 * SECOND
                end
            end
        end
    end
    return false
end

local function try_defence(builder, menu, reach)
    if #menu.defences == 0 or counts.plant == 0 or crowded(0.8) then return false end
    if reach >= 3000 and more.try_rear(builder, menu) then return true end
    if try_front(builder, menu, reach) then return true end
    local ground, air = guns_of("ground"), guns_of("air")
    local most = math.min(hard() and 40 or (easy() and 8 or 20), 3 + counts.plant + math.floor(counts.mex / 2) + math.floor(#hits / 4))
    if ground + air >= most then return false end
    -- One in four watches the sky, more once the enemy has aircraft.
    local kind = "ground"
    if air < math.floor(ground / 4) or (enemy_aircraft > 0 and air < math.min(2 + enemy_aircraft / 3, ground + 1)) then kind = "air" end
    local record = choose_gun(menu, kind)
    if record == nil then
        kind = kind == "air" and "ground" or "air"
        record = choose_gun(menu, kind)
    end
    if record == nil then return false end
    local cost = field(record, "buildcostmetal")
    -- Metal lying idle may go into guns too, once there are factories enough.
    local idle = metal_floating() and num(me.metal) > cost and working_plants() >= plants_wanted()
    if gun_metal < cost and not idle then return false end
    local post = gun_post(builder, kind, reach)
    if post == nil then return false end
    -- Guns stand a little ahead, on the side the enemy comes from.
    local far = math.max(math.sqrt(distance2(post.x, post.z, enemy_base.x, enemy_base.z)), 1)
    local ahead = kind == "ground" and math.min(150, far / 3) or 0
    local gx = post.x + (enemy_base.x - post.x) / far * ahead
    local gz = post.z + (enemy_base.z - post.z) / far * ahead
    local ok, px, pz = place(builder, record, gx, gz, 170, 110, true)
    if not ok then return false end
    gun_metal = math.max(0, gun_metal - cost)
    gun_orders[builder.id] = { x = px, z = pz, kind = kind, cost = cost, tick = me.tick, till = me.tick + 120 * SECOND }
    if DEBUG then print(string.format("gun order %s at %.0f,%.0f", tostring(record.unitname), px, pz)) end
    return true
end

local function help_a_plant(builder)
    local x, z = at(builder)
    local best, best_distance
    for plant_id, plant in pairs(plants) do
        if alive(plant) and me.tick >= (no_guard[plant_id] or 0) then
            local px, pz = at(plant)
            local d = distance2(x, z, px, pz)
            if best_distance == nil or d < best_distance then best, best_distance = plant, d end
        end
    end
    if best ~= nil then return more.assist(builder, best) == true end
    return false
end

-- One aircraft takes a factory alone the better part of two minutes, so two
-- builders lend it a hand.
local air_help = {}

local function help_aircraft(builder)
    local n = 0
    for id, till in pairs(air_help) do
        if till <= me.tick or id == builder.id then air_help[id] = nil else n = n + 1 end
    end
    if hard() or n >= 2 or counts.builder < 5 or energy_short() then return false end
    for id, plant in pairs(air_plants) do
        if alive(plant) and not free(plant) then
            if more.assist(builder, plant) ~= true then return false end
            air_help[builder.id] = me.tick + 25 * SECOND
            return true
        end
    end
    return false
end

-- Own buildings still going up, looked up every two seconds.
local rising = {}
function more.going_up() return rising end
local rising_at = -1000

local function look_at_rising()
    if me.tick - rising_at < 2 * SECOND then return end
    rising_at = me.tick
    rising = {}
    more.rising = rising
    me:each_unit(function(unit)
        if unit.finished == false and unit.type ~= nil and structure(unit.type) then
            rising[#rising + 1] = unit
        end
    end)
end

function more.expand_air()
    local builder = more.engineer
    if not alive(builder) or not more.air_ready()
        or me.tick < air_order_after or crowded(0.88) then return end
    local wanted = metal_income() >= 45 and 2 or 1
    if more.yards() >= wanted then
        if not free(builder) then return end
        for _, plant in pairs(plants) do
            if alive(plant) and plant_menu(plant.type).fighter then
                more.assisting = more.assist(builder, plant) == true
                return
            end
        end
        return
    end
    if not more.assisting and not free(builder) then return end
    local record = more.air_yard(builder.type)
    if not record then return end
    for _, unit in ipairs(rising) do
        if more.name(unit.type) == more.name(record) then return end
    end
    local ok, x, z = place_at_back(builder, record, 250)
    air_order_after = me.tick + (ok and 60 or 10) * SECOND
    if ok then
        more.assisting = false
        yards[#yards + 1] = { x = x, z = z, tick = me.tick, by = builder.id }
    end
end

-- Joins in on the nearest factory going up: many hands finish it sooner.
local no_help = {}  -- builder id -> tick until which it helps nobody
local function help_a_build(builder, reach)
    if (no_help[builder.id] or 0) > me.tick then return false end
    local x, z = at(builder)
    local best, best_distance
    for index = 1, #rising do
        local unit = rising[index]
        if alive(unit) and unit.finished == false and is_plant(unit.type) then
            local ux, uz = at(unit)
            local d = distance2(x, z, ux, uz)
            if d <= reach * reach and (best == nil or d < best_distance) then best, best_distance = unit, d end
        end
    end
    return best ~= nil and builder:help(best) == true
end

-- The commander builds all game long, and helps others more as time goes on. For
-- ten minutes it only builds; until twenty it leaves that for what costs most,
-- an advanced factory or a fusion plant; after that for anything of some size.
function more.worth_helping() return me.tick < 1200 * SECOND and 800 or 250 end
function more.building_time() return me.tick < 600 * SECOND end
more.lent = {}
function more.lend_a_hand(builder, least)
    local held = more.lent
    if held.unit ~= nil and alive(held.unit) and held.unit.finished == false and builder:head_order() == "HelpBuild" then return true end
    local x, z = at(builder)
    local best, best_score
    for index = 1, #rising do
        local unit = rising[index]
        if alive(unit) and unit.finished == false and structure(unit.type) then
            local ux, uz = at(unit)
            if distance2(ux, uz, base.x, base.z) < 1000 * 1000 and field(unit.type, "buildcostmetal") >= (least or 0)
                and not more.danger(ux, uz) then
                local score = (field(unit.type, "buildcostmetal") + 50) / (math.sqrt(distance2(x, z, ux, uz)) + 200)
                if best == nil or score > best_score then best, best_score = unit, score end
            end
        end
    end
    if best == nil or builder:help(best) ~= true then return false end
    held.unit = best
    return true
end

-- A builder that stands still with nothing going up beside it is stuck on an
-- order it cannot carry out. It is stopped, so that it gets another.
local still = {}
-- Whether the ground a unit can reach from here is only a small pocket.
function more.walled_in(x, z, record)
    -- Right beside a building its own cell counts as taken: start from any free
    -- one within a step or two.
    local seen, queue, n = {}, {}, 0
    for dx = -2, 2 do
        for dz = -2, 2 do
            local cx, cz = math.floor(x / 16) + dx, math.floor(z / 16) + dz
            if (game.map:passable(record, cx, cz) or 0) ~= 0 then
                queue[#queue + 1] = { cx, cz }
                seen[cx * 4096 + cz] = true
            end
        end
    end
    while n < #queue do
        n = n + 1
        if n > 90 then return false end
        local cx, cz = queue[n][1], queue[n][2]
        for _, step in ipairs({ { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } }) do
            local nx, nz = cx + step[1], cz + step[2]
            local key = nx * 4096 + nz
            if not seen[key] then
                seen[key] = true
                if (game.map:passable(record, nx, nz) or 0) ~= 0 then queue[#queue + 1] = { nx, nz } end
            end
        end
    end
    return true
end

-- It takes down the cheapest building beside it and gets its metal back.
-- Trees and rocks. A unit does not see them coming: they are not on the map that
-- paths are looked for on, so a tree in a factory's doorway shuts it for good.
-- The grid says roughly where some stand; each cell there is then told to be
-- reclaimed, and those with nothing on them are over at once.
function more.look_at_trees()
    if more.tree_grid ~= nil and me.tick - more.tree_tick < 20 * SECOND then return more.tree_grid end
    local ok, grid = pcall(brain.grid, { "reclaim_energy", "reclaim_metal" }, 128)
    more.tree_grid, more.tree_tick = ok and grid or false, me.tick
    return more.tree_grid
end

function more.tree_near(x, z)
    local grid = more.look_at_trees()
    if not grid then return false end
    local col = math.floor(x * 128 / num(game.map.world_width)) + 1
    local row = math.floor(z * 128 / num(game.map.world_height)) + 1
    if col < 1 or row < 1 or col > 128 or row > 128 then return false end
    local index = (row - 1) * 128 + col
    return num(grid:get(index)) > 0 or num(grid:get(16384 + index)) > 0
end

-- Clears a rectangle, `most` cells of it at the outside. Returns how many cells
-- were ordered. They are queued behind what the builder is doing.
function more.clear_trees(builder, x1, z1, x2, z2, most)
    if builder.type.canreclamate ~= true or builder.type.canfly == true then return 0 end
    local bx, bz = at(builder)
    local cells = {}
    for cz = math.floor(z1 / 16), math.floor(z2 / 16) do
        for cx = math.floor(x1 / 16), math.floor(x2 / 16) do
            local x, z = cx * 16 + 8, cz * 16 + 8
            if more.tree_near(x, z) then cells[#cells + 1] = { x = x, z = z, d = distance2(bx, bz, x, z) } end
        end
    end
    table.sort(cells, function(a, b)
        if a.d ~= b.d then return a.d < b.d end
        if a.x ~= b.x then return a.x < b.x end
        return a.z < b.z
    end)
    local n = 0
    for index = 1, math.min(#cells, most) do
        if builder:reclaim({ x = cells[index].x, z = cells[index].z }, true) == true then n = n + 1 end
    end
    return n
end

function more.clear_door(builder, x, z)
    local n = more.clear_trees(builder, x - 40, z + 24, x + 40, z + 150, 48)
    if DEBUG and n > 0 then print("clears a doorway, " .. n .. " cells, at " .. math.floor(x) .. "," .. math.floor(z)) end
    return n
end

more.broke = {}
function more.break_out(builder, x, z)
    local best, price
    -- The cheapest one first. When that did not open the way, the one that stands
    -- nearest to the way to the front.
    local again = hard() and rally ~= nil and me.tick - (more.broke[builder.id] or -100000) < 90 * SECOND
    more.broke[builder.id] = me.tick
    local wx, wz = x, z
    if again then
        local far = math.max(math.sqrt(distance2(x, z, rally.x, rally.z)), 1)
        wx, wz = x + (rally.x - x) / far * 70, z + (rally.z - z) / far * 70
    end
    me:each_unit(function(unit)
        local record = unit.type
        if record ~= nil and structure(record) and unit.finished ~= false and not is_plant(record)
            and (not is_mex(record) or (builder == commander and more.metal_map()))
            and record.canattack ~= true and field(record, "buildcostmetal") <= 400 then
            local ux, uz = at(unit)
            local worth = again and distance2(wx, wz, ux, uz) or field(record, "buildcostmetal")
            if distance2(x, z, ux, uz) < 110 * 110 and (best == nil or worth < price) then
                best, price = unit, worth
            end
        end
    end)
    if best == nil or builder:reclaim(best) ~= true then return false end
    -- Nobody fills the gap again before it is out.
    if hard() then
        local ux, uz = at(best)
        bad_sites[#bad_sites + 1] = { x = ux, z = uz, till = me.tick + 90 * SECOND }
    end
    busy_until[builder.id] = me.tick + 25 * SECOND
    if DEBUG then print("walled in, taking down " .. more.name(best.type)) end
    return true
end

more.stay, more.cut = {}, {}
local function unstick(builder)
    local id = builder.id
    local x, z = at(builder)
    if hard() and builder.type.canfly ~= true then
        local stay = more.stay[id]
        if stay == nil or distance2(x, z, stay.x, stay.z) > 40 * 40 then more.stay[id] = { x = x, z = z, tick = me.tick }
        elseif me.tick - stay.tick > (builder ~= commander and 40 or (me.tick - (more.broke[id] or -100000) < 60 * SECOND and 7 or 15)) * SECOND then
            stay.tick = me.tick
            if more.walled_in(x, z, builder.type) and more.break_out(builder, x, z) then
                -- Once out it walks off first, or it would shut itself in again.
                if builder == commander then
                    more.airing = me.tick + 40 * SECOND
                    busy_until[id] = me.tick + 8 * SECOND
                end
                return
            end
        end
    end
    local entry = still[id]
    if entry == nil or distance2(x, z, entry.x, entry.z) > 24 * 24 or free(builder) then
        still[id] = { x = x, z = z, tick = me.tick }
        return
    end
    if me.tick - entry.tick < 20 * SECOND then return end
    entry.tick = me.tick
    -- Standing still is what helping a factory looks like.
    if hard() and more.at_it(builder) then return end
    -- Close to something that is going up it may well be at work on it. One that
    -- is only walking is not: its way is blocked.
    local function through_the_trees()
        if not hard() or (more.cut[id] or 0) > me.tick or not more.tree_near(x, z)
            and not more.tree_near(x + 32, z) and not more.tree_near(x - 32, z) and not more.tree_near(x, z + 32)
            and not more.tree_near(x, z - 32) then return false end
        more.cut[id] = me.tick + 60 * SECOND
        builder:stop()
        local n = more.clear_trees(builder, x - 56, z - 56, x + 56, z + 72, 49)
        if n == 0 then return false end
        if DEBUG then print("cuts its way out, " .. n .. " cells, at " .. math.floor(x) .. "," .. math.floor(z)) end
        busy_until[id] = me.tick + 6 * SECOND
        return true
    end
    if builder:head_order() == "Move_Ground" then
        if through_the_trees() then return end
        builder:stop()
        busy_until[id] = me.tick + SECOND
        return
    end
    for index = 1, #rising do
        local unit = rising[index]
        if alive(unit) then
            local ux, uz = at(unit)
            if distance2(x, z, ux, uz) < 220 * 220 then return end
        end
    end
    if through_the_trees() then return end
    builder:stop()
    busy_until[id] = me.tick + SECOND
end

-- A builder that is free again while the factory it was sent to build never
-- started: that site does not work.
local function drop_failed_yard(id)
    for index = #yards, 1, -1 do
        local yard = yards[index]
        if yard.by == id and yard.built ~= true then
            local started = false
            for other = 1, #rising do
                local ux, uz = at(rising[other])
                if distance2(ux, uz, yard.x, yard.z) < 100 * 100 then started = true break end
            end
            if not started then
                bad_sites[#bad_sites + 1] = { x = yard.x, z = yard.z, till = me.tick + 240 * SECOND }
                table.remove(yards, index)
            end
        end
    end
end

-- Gives a free builder its next job. The order of the tries is the plan.
-- The commander's first orders, one letter each: m an extractor, e power, p a
-- factory. Energy is what runs out first: an extractor takes as much of it as
-- windmills give in most of a minute, and the first builder four times that.
local OPENINGS = {
    -- With an ordinary start: power and the nearest metal, all beside the
    -- commander, then the factory. Every long walk here delays that factory.
    compact = "ssmmp",
    low = "meepem",
    -- With enough in store to pay for a factory at once, that comes first. The
    -- economy only comes before it when it has to be paid for out of income.
    middle = "pmeeme",
    rich = "pepmme",
}
local opening = { at = 1 }

local function open_game(builder, menu)
    if opening.list == nil then
        opening.list = OPENINGS.low
        if rich_start then opening.list = OPENINGS.rich
        elseif num(me.metal) >= 1800 and num(me.energy) >= 1800 then opening.list = OPENINGS.middle
        elseif hard() and not air_war and not metal_map() then opening.list = OPENINGS.compact end
    end
    local list = opening.list
    while opening.at <= #list do
        local what = list:sub(opening.at, opening.at)
        opening.at = opening.at + 1
        if what == "s" then
            local x, z = at(builder)
            for _, record in ipairs(menu.energy) do
                local name = more.name(record)
                if (name == "ARMSOLAR" or name == "CORSOLAR")
                    and place(builder, record, x, z, 160, 190, true, true) then return true end
            end
            if try_energy(builder, menu) then return true end
        end
        if what == "m" then
            local compact = hard() and not air_war and not metal_map()
            if try_mex(builder, menu, compact and 320 or 1500, compact) then return true end
        end
        if what == "e" and try_energy(builder, menu) then return true end
        if what == "p" and (rich_start or working_plants() + plant_orders_now() == 0) and try_plant(builder, menu) then return true end
    end
    return false
end

-- When the commander was last shot at, and whether it is badly hurt.
local com = { hit = -100000, fleeing_until = 0, in_vain = {}, alarm = -100000 }
function more.alarmed() return me.tick - com.alarm < 5 * SECOND end
local function commander_hurt()
    local health = num(commander.health_percent)
    if health > 0 and health <= 1 then health = health * 100 end
    return health > 0 and health < 55
end

-- A builder offering a strategic silo has reached the advanced build tree.
-- Leave the early economy alone and fund only one silo at a time.
function more.has_fusion()
    for id, plant in pairs(more.fusion) do
        if alive(plant) and plant.finished ~= false then return true end
        more.fusion[id] = nil
    end
    return false
end

function more.can_fund(metal, energy, seconds)
    if not more.has_fusion() or metal_income() < 30 or energy_income() < 1000 then return false end
    local m, e = num(me.metal), num(me.energy)
    local ms, es = num(me.metal_storage), num(me.energy_storage)
    if m < math.max(400, ms * 0.50) or e < math.max(1000, es * 0.65) then return false end
    return m - ms * 0.25 + seconds * (metal_income() - num(me.metal_requested)) >= metal
        and e - es * 0.30 + seconds * (energy_income() - num(me.energy_requested)) >= energy
end

-- Fusion gives more power for its metal than solar plants do, and the
-- advanced aircraft and missiles run on power. The general power rule only
-- ever found the small plants, so advanced builders see to it themselves.
more.fusion_after = 0
-- These are far bigger than anything else behind the factories, so the search
-- goes on past the crowded middle of the base.
function more.place_big(builder, record)
    for index = 1, #more.lots do
        local lot = more.lots[index]
        if not lot.used then
            local _, _, px, pz = brain.place(record, { x = lot.x, z = lot.z }, 48, 0)
            if px ~= nil and not more.before_door(record, num(px), num(pz)) and builder:build(record, { x = px, z = pz }, 0) == true then
                lot.used = true
                if DEBUG then print("lot taken by " .. more.name(record)) end
                return true
            end
        end
    end
    if place_behind(builder, record) then return true end
    for radius = 700, 1500, 400 do
        if place(builder, record, base.x, base.z, radius, 150) then return true end
    end
    return false
end

function more.try_fusion(builder, menu)
    if me.tick < more.fusion_after or crowded(0.9) then return false end
    local n = 0
    for id, plant in pairs(more.fusion) do
        if alive(plant) then n = n + 1 else more.fusion[id] = nil end
    end
    -- The first one is what the advanced builder is for. More follow the income.
    local first = n == 0 and metal_income() >= 18
    if not first and n >= math.min(3, math.floor(metal_income() / 35)) then return false end
    local wait = first and 240 or 120
    for _, unit in ipairs(rising) do
        if more.fusions[more.name(unit.type)] then return false end
    end
    local best
    for _, record in ipairs(menu.energy) do
        if more.fusions[more.name(record)] and (best == nil or field(record, "buildcostmetal") < field(best, "buildcostmetal")) then best = record end
    end
    if best == nil or num(me.metal) + metal_income() * wait < field(best, "buildcostmetal")
        or num(me.energy) + energy_income() * wait < field(best, "buildcostenergy") then return false end
    local placed = more.place_big(builder, best)
    more.fusion_after = me.tick + (placed and 90 or 10) * SECOND
    if placed and DEBUG then print("fusion order " .. tostring(best.unitname)) end
    return placed
end

function more.try_silo(builder, record)
    if not record or more.silo or me.tick < more.silo_after or crowded(0.9) then return false end
    for _, unit in ipairs(rising) do
        if more.launchers[more.name(unit.type)] then return false end
    end
    -- The long gun comes first, wherever its shells can reach the enemy.
    if not more.has_bertha() and more.bertha_wanted(builder) then return false end
    if not more.can_fund(field(record, "buildcostmetal"), field(record, "buildcostenergy"), 180) then
        return false
    end
    local placed = more.place_big(builder, record)
    if placed and DEBUG then print("silo order") end
    more.silo_after = me.tick + (placed and 90 or 10) * SECOND
    return placed
end

-- Score overlapping discs on a half-radius grid. Each structure touches
-- only a handful of cells, including centres between adjacent buildings.
function more.dense_base(unit, weapon)
    local radius = math.max(64, field(weapon, "areaofeffect") / 2)
    local spacing = math.floor(radius / 2)
    local width, height = num(game.map.world_width), num(game.map.world_height)
    local stride = math.floor(height / spacing) + 1
    local allies, cells, friendly = { [me.player] = true }, {}, {}
    for _, row in ipairs(me:players()) do
        if row.allied then allies[row.player] = true end
    end
    game.units:each(function(other)
        if not alive(other) then return end
        local x, z = at(other)
        if allies[other.owner] then
            friendly[#friendly + 1] = { x = x, z = z }
            return
        end
        local record = other.type
        if not record or not structure(record) or other.finished == false then return end
        local name = more.name(record)
        local value = 0
        if more.fusions[name] or more.launchers[name] then value = 5
        elseif record.builder == true or more.heavy[name] then value = 4
        elseif record.canattack == true then value = 3
        elseif energy_output(record) > 0 or is_mex(record) or is_maker(record) or is_radar(record) then value = 2
        elseif store_kind(record) then value = 1 end
        if value == 0 then return end
        for i = math.ceil((x - radius) / spacing), math.floor((x + radius) / spacing) do
            local cx = i * spacing
            for j = math.ceil((z - radius) / spacing), math.floor((z + radius) / spacing) do
                local cz = j * spacing
                local d = distance2(cx, cz, x, z)
                if d < radius * radius and cx >= 0 and cz >= 0 and cx < width and cz < height then
                    local key = i * stride + j
                    local cell = cells[key] or { x = cx, z = cz, count = 0, value = 0, key = key }
                    cell.count = cell.count + 1
                    cell.value = cell.value + value * (1 - 0.75 * d / (radius * radius))
                    cells[key] = cell
                end
            end
        end
    end)
    -- Veto nearby friendly positions using the same grid, including allies
    -- moving through the base. Do this on the actual firing tick.
    local safe = radius + spacing
    for _, friend in ipairs(friendly) do
        for i = math.ceil((friend.x - safe) / spacing), math.floor((friend.x + safe) / spacing) do
            for j = math.ceil((friend.z - safe) / spacing), math.floor((friend.z + safe) / spacing) do
                local key = i * stride + j
                local cell = cells[key]
                if cell and distance2(friend.x, friend.z, cell.x, cell.z) <= safe * safe then cells[key] = nil end
            end
        end
    end
    local best
    for _, cell in pairs(cells) do
        if cell.count >= 3 and (not best or cell.count > best.count or
            (cell.count == best.count and (cell.value > best.value or
            (cell.value == best.value and cell.key < best.key)))) then
            if unit:reaches({ x = cell.x, z = cell.z }) then best = cell end
        end
    end
    return best
end

-- The missile builds on the secondary queue. Observe it starting and
-- finishing before issuing a ground attack. Never queue a batch.
function more.mind_silo()
    local silo = more.silo
    if not silo then return end
    local unit = silo.unit
    if not alive(unit) then more.silo = nil return end
    if me.tick < silo.after then return end
    local weapon = weapons[unit.type.weapon1]
    if not weapon or weapon.stockpile ~= true or weapon.interceptor == true then return end
    local busy = unit:has_background_order()
    if busy == nil then return end
    if busy then
        silo.building = true
        return
    end
    if silo.building then
        silo.ready, silo.building = true, false
    end
    if silo.ready then
        local target = more.dense_base(unit, weapon)
        silo.after = me.tick + 10 * SECOND
        if target and unit:attack_ground({ x = target.x, z = target.z }) == true then
            silo.ready, silo.after = false, me.tick + 30 * SECOND
            if DEBUG then print("nuke fired at " .. target.count .. " buildings") end
        end
    elseif more.can_fund(field(weapon, "metalpershot"), field(weapon, "energypershot"),
        math.max(1, field(weapon, "reloadtime") / SECOND) * 2) then
        if unit:stockpile(1) == true then
            if DEBUG then print("nuke ordered") end
            silo.after = me.tick + 10 * SECOND
        end
    end
end

-- Two more builders put the first advanced factory and the first fusion plant
-- up together: alone either takes minutes.
more.hands = {}
-- The Krogoth: CORE's last word. Its factory comes once there is a fusion plant and
-- an income that can feed it, and the builders help it along.
more.gantry_after, more.gantry_hands = 0, {}
function more.try_gantry(builder, menu)
    if me.tick < more.gantry_after or alive(more.gantry) or crowded(0.9) or not more.has_fusion()
        or metal_income() < 38 or energy_income() < 800 or more.hits_at_home() > 2 then return false end
    local record
    for index = 1, #menu.plants do
        if more.name(menu.plants[index]) == "CORGANT" then record = menu.plants[index] end
    end
    if record == nil then return false end
    for _, unit in ipairs(rising) do
        if more.name(unit.type) == "CORGANT" then return false end
    end
    if num(me.metal) + metal_income() * 150 < field(record, "buildcostmetal") then return false end
    local placed = more.place_big(builder, record)
    more.gantry_after = me.tick + (placed and 90 or 10) * SECOND
    if placed and DEBUG then print("gantry order") end
    return placed
end

function more.feed_gantry(plant)
    if metal_income() < 35 or crowded(0.95) then return end
    local record = plant_menu(plant.type).combat[1]
    if record ~= nil and plant:queue(record) == true and DEBUG then print("krogoth started") end
end

function more.help_gantry(builder)
    if not alive(more.gantry) or free(more.gantry) or num(me.energy) < num(me.energy_storage) * 0.2 then return false end
    local n = 0
    for id, till in pairs(more.gantry_hands) do
        if till <= me.tick or id == builder.id then more.gantry_hands[id] = nil else n = n + 1 end
    end
    -- More than these only get in each other's way.
    if n >= 4 or more.assist(builder, more.gantry) ~= true then return false end
    more.gantry_hands[builder.id] = me.tick + 25 * SECOND
    if DEBUG and me.tick % 900 < STEP then print("hands on the gantry: " .. n + 1) end
    return true
end

function more.help_big(builder)
    local big
    for _, unit in ipairs(rising) do
        if alive(unit) and unit.finished == false and unit.type ~= nil then
            local name = more.name(unit.type)
            if more.fusions[name] and not more.has_fusion() then big = unit
            elseif big == nil and (more.long_guns[name] or more.beam_guns[name]) then big = unit
            elseif big == nil and is_plant(unit.type) and field(unit.type, "buildcostmetal") > 1500 then big = unit end
        end
    end
    if big == nil then return false end
    local n = 0
    for id, till in pairs(more.hands) do
        if till < me.tick then more.hands[id] = nil elseif id ~= builder.id then n = n + 1 end
    end
    local x, z = at(builder)
    local bx, bz = at(big)
    -- One builder alone takes eight minutes over a fusion plant.
    local spare = num(me.metal) > num(me.metal_storage) * 0.3
    if n >= (spare and 4 or 2) or distance2(x, z, bx, bz) > (spare and 1800 or 1000) ^ 2 or builder:help(big) ~= true then return false end
    more.hands[builder.id] = me.tick + 16 * SECOND
    return true
end

-- The guns the enemy has standing together, by what they cost: the wall a wave
-- would have to get through. Looked at every ten seconds.
more.wall, more.wall_after, more.held_since = 0, 0, nil
function more.look_at_wall()
    if me.tick < more.wall_after then return more.wall end
    more.wall_after = me.tick + 10 * SECOND
    more.look_at_enemies()
    local list = {}
    for index = 1, #more.seen do
        local enemy = more.seen[index]
        if enemy.record.canattack == true and structure(enemy.record) and alive(enemy.unit) and enemy.unit.finished ~= false then
            list[#list + 1] = { x = enemy.x, z = enemy.z, cost = field(enemy.record, "buildcostmetal") }
        end
    end
    more.wall = 0
    for i = 1, #list do
        local sum = 0
        for j = 1, #list do
            if distance2(list[i].x, list[i].z, list[j].x, list[j].z) < 450 * 450 then sum = sum + list[j].cost end
        end
        if sum > more.wall then more.wall = sum end
    end
    return more.wall
end

-- A gun that reaches across the map, against an enemy that sits behind its
-- walls: ARM's Big Bertha, CORE's Intimidator. It wants a lot of power.
more.berthas, more.bertha_after = {}, 0
-- Whether its shells come down on the enemy's base from ours: near enough, and
-- with no hill in the way of the low arc they fly in.
function more.bertha_helps(record)
    local key = more.name(record)
    more.shots = more.shots or {}
    if more.shots[key] ~= nil then return more.shots[key] end
    local from = { x = math.floor(base.x), z = math.floor(base.z) }
    local to = { x = math.floor(enemy_base.x), z = math.floor(enemy_base.z) }
    local map = game.map
    local ok, reach = pcall(function() return map:reaches(record, from, to) end)
    local answer, why = ok and reach == true, ok and tostring(reach) or "error"
    if answer then
        local weapon = weapons[record.weapon1]
        local v = weapon and field(weapon, "weaponvelocity") * SECOND or 0
        local g = num(map.gravity) > 0 and num(map.gravity) or 112
        local far = math.sqrt(distance2(from.x, from.z, to.x, to.z))
        local function ground(x, z) return num(map:height(math.floor(x / 16), math.floor(z / 16))) end
        local y0, y1 = ground(from.x, from.z) + 60, ground(to.x, to.z)
        if v > 0 and weapon.ballistic == true then
            local a = g * far * far / (2 * v * v)
            local root = far * far - 4 * a * (y1 - y0 + a)
            if root < 0 then answer, why = false, "short"
            else
                local slope = (far - math.sqrt(root)) / (2 * a)
                -- The last stretch may graze: a base has more than one building.
                for step_on = 1, math.floor(far * 0.93 / 64) do
                    local d = step_on * 64
                    local y = y0 + slope * d - a * d * d / (far * far)
                    if ground(from.x + (to.x - from.x) * d / far, from.z + (to.z - from.z) * d / far) > y then
                        answer, why = false, "hill at " .. d
                        break
                    end
                end
            end
        end
    end
    more.shots[key] = answer
    if DEBUG then print("long gun " .. key .. " helps here: " .. tostring(answer) .. " " .. why) end
    return answer
end

function more.has_bertha()
    for id, gun in pairs(more.berthas) do
        if not alive(gun) then more.berthas[id] = nil
        elseif gun.finished ~= false then return true end
    end
    return false
end

-- Whether a long gun would be of use on this map to a builder that makes one.
function more.bertha_wanted(builder)
    local list = builder_menu(builder.type).defences
    for index = 1, #list do
        if more.long_guns[more.name(list[index])] then return more.bertha_helps(list[index]) end
    end
    return false
end

function more.try_bertha(builder, menu)
    if me.tick < more.bertha_after or crowded(0.9) or me.tick < 900 * SECOND or more.hits_at_home() > 4
        or metal_income() < 24 or energy_income() < 700 or not (more.has_fusion() or energy_income() >= 1000) then return false end
    local n = 0
    for id, gun in pairs(more.berthas) do
        if alive(gun) then n = n + 1 else more.berthas[id] = nil end
    end
    if n >= math.min(3, math.floor(metal_income() / 24)) then return false end
    -- For metal that nothing else is using, or against a wall of guns.
    if not metal_floating() and more.look_at_wall() < 700 and not (n == 0 and more.has_fusion() and num(me.metal) > num(me.metal_storage) * 0.5) then return false end
    for _, unit in ipairs(rising) do
        if alive(unit) and unit.type ~= nil and more.long_guns[more.name(unit.type)] then return false end
    end
    local record
    for index = 1, #menu.defences do
        if more.long_guns[more.name(menu.defences[index])] then record = menu.defences[index] end
    end
    if record == nil or not more.bertha_helps(record) or num(me.metal) + metal_income() * 150 < field(record, "buildcostmetal") then return false end
    local placed = more.place_big(builder, record)
    more.bertha_after = me.tick + (placed and 90 or 10) * SECOND
    if placed and DEBUG then print("long gun order " .. more.name(record)) end
    return placed
end

-- What it shoots at: what makes the enemy strong first, wherever it is known.
function more.mind_berthas()
    if me.tick % (5 * SECOND) >= STEP or next(more.berthas) == nil then return end
    more.look_at_enemies()
    for id, gun in pairs(more.berthas) do
        if not alive(gun) then more.berthas[id] = nil
        elseif free(gun) and gun.finished ~= false then
            local best, best_score
            for index = 1, #(more.seen or {}) do
                local enemy = more.seen[index]
                if alive(enemy.unit) and enemy.record ~= nil and structure(enemy.record) and gun:reaches({ x = math.floor(enemy.x), z = math.floor(enemy.z) }) then
                    local name = more.name(enemy.record)
                    local score = field(enemy.record, "buildcostmetal")
                    if more.long_guns[name] or more.launchers[name] then score = score * 4
                    elseif more.fusions[name] then score = score * 3
                    elseif is_plant(enemy.record) then score = score * 2 end
                    if best == nil or score > best_score then best, best_score = enemy, score end
                end
            end
            if best ~= nil then
                if gun:attack(best.unit) == true and DEBUG then print("long gun at " .. more.name(best.record)) end
            elseif num(me.energy) > num(me.energy_storage) * 0.6 then
                -- Nothing in sight: blind, at where the enemy's base must be.
                local spot = { x = math.floor(enemy_base.x + brain.random(801) - 401), z = math.floor(enemy_base.z + brain.random(801) - 401) }
                if gun:reaches(spot) and gun:attack_ground(spot) == true and DEBUG then print("long gun fires blind") end
            end
        end
    end
end

-- The gun that burns through anything on the ground, once a fusion plant feeds
-- it: ARM's Annihilator, CORE's Doomsday Machine. Two or three of them, on the
-- side of the base the enemy comes from but behind the line of towers.
more.beams, more.beam_after = {}, 0
function more.try_beam(builder, menu)
    if me.tick < more.beam_after or crowded(0.9) or not more.has_fusion() or metal_income() < 24 or energy_income() < 800 then return false end
    if not more.has_bertha() and more.bertha_wanted(builder) and more.hits_at_home() <= 2 then return false end
    local n = 0
    for id, gun in pairs(more.beams) do
        if alive(gun) then n = n + 1 else more.beams[id] = nil end
    end
    if n >= math.min(3, math.floor(metal_income() / 20)) then return false end
    for _, unit in ipairs(rising) do
        if alive(unit) and unit.type ~= nil and more.beam_guns[more.name(unit.type)] then return false end
    end
    local record
    for index = 1, #menu.defences do
        if more.beam_guns[more.name(menu.defences[index])] then record = menu.defences[index] end
    end
    if record == nil or num(me.metal) < num(me.metal_storage) * 0.4
        or num(me.metal) + metal_income() * 120 < field(record, "buildcostmetal") then return false end
    local far = math.max(math.sqrt(distance2(base.x, base.z, enemy_base.x, enemy_base.z)), 1)
    local ux, uz = (enemy_base.x - base.x) / far, (enemy_base.z - base.z) / far
    local ahead = far * 0.4
    if #front > 0 then ahead = (front[1].x - base.x) * ux + (front[1].z - base.z) * uz end
    ahead = math.max(300, math.min(1100, ahead - 500))
    local side = (n % 3 == 0 and 0 or n % 3 == 1 and 350 or -350)
    local placed = place(builder, record, base.x + ux * ahead - uz * side, base.z + uz * ahead + ux * side, 320, 120, true)
    more.beam_after = me.tick + (placed and 60 or 10) * SECOND
    if placed and DEBUG then print("beam gun order " .. more.name(record)) end
    return placed
end

more.try_plant, more.try_advanced = try_plant, try_advanced
-- Two vehicle plants and two kbot labs for a start, then a third and a fourth
-- vehicle plant as soon as there is metal in store to feed them.
function more.try_vehicles(builder, menu)
    local income = metal_income()
    if income < 22 or crowded(0.85) or num(me.metal) < num(me.metal_storage) * 0.35 then return false end
    local n = more.basics()
    if n.vehicle < 2 or n.kbot < 1 or plant_orders_now() > 0 then return false end
    -- The advanced factory comes between the third and the fourth.
    if n.vehicle >= 3 and not more.second_level() then
        return me.tick > 720 * SECOND and more.try_advanced(builder, menu)
    end
    if more.second_level() and more.try_advanced(builder, menu) then return true end
    if n.vehicle >= (income >= 30 and 4 or 3) then return false end
    more.extra = 10
    local placed = more.try_plant(builder, menu, "vehicle")
    more.extra = 0
    return placed
end

-- A builder with nothing on the list still makes something. It never stands by a
-- factory: that spends the same metal a little sooner and leaves nothing behind.
-- First what brings metal in, wrecks and then power for converters; then a hand
-- with what another builder has going up; then more guns.
function more.make_something(builder, menu)
    local id = builder.id
    if try_wreck(builder, 3000, 1300) then
        busy_until[id] = me.tick + 4 * SECOND
        return true
    end
    -- Only with metal the factories leave over: the army comes first.
    if #menu.makers > 0 and not crowded(0.7) and num(me.metal) > num(me.metal_storage) * 0.3 then
        if try_maker(builder, menu) then return true end
        if energy_income() < 6000 and try_energy(builder, menu) then return true end
    end
    local x, z = at(builder)
    local best, best_distance
    for index = 1, #rising do
        local unit = rising[index]
        if alive(unit) and unit.finished == false and structure(unit.type) and field(unit.type, "buildcostmetal") >= 60 then
            local n = 0
            for other, held in pairs(more.joined) do
                if held.till < me.tick then more.joined[other] = nil
                elseif other ~= id and held.unit == unit.id then n = n + 1 end
            end
            local ux, uz = at(unit)
            local d = distance2(x, z, ux, uz)
            if n < 2 and d < 2000 * 2000 and (not menu.second or more.homely(ux, uz)) and (best == nil or d < best_distance) and not more.danger(ux, uz) then best, best_distance = unit, d end
        end
    end
    if best ~= nil and builder:help(best) == true then
        more.joined[id] = { unit = best.id, till = me.tick + 12 * SECOND }
        helping[id] = true
        busy_until[id] = me.tick + 10 * SECOND
        return true
    end
    return num(me.metal) > num(me.metal_storage) * 0.4 and try_defence(builder, menu, 3000)
end
more.joined = {}

local function task(builder, is_commander)
    local id = builder.id
    if (busy_until[id] or 0) > me.tick then return end
    if not free(builder) then return end
    local menu = builder_menu(builder.type)
    helping[id] = nil
    drop_failed_yard(id)
    for index = 1, #spots do
        if spots[index].by == id then spots[index].by = nil end
    end
    local reach = is_commander and (counts.plant == 0 and 1500 or (hard() and 1300 or 700)) or 100000
    if is_commander and commander_hurt() then reach = 350 end
    busy_until[id] = me.tick + 2 * SECOND
    -- What it was building when it was hit is finished first.
    if is_commander and me.tick - com.hit < 4 * SECOND and help_a_build(builder, 250) then
        helping[id] = true
        busy_until[id] = me.tick + 5 * SECOND
        return
    end
    if is_commander and (more.airing or 0) > me.tick and rally ~= nil then
        more.airing = 0
        local far = math.max(math.sqrt(distance2(base.x, base.z, rally.x, rally.z)), 1)
        builder:move({ x = math.floor(base.x + (rally.x - base.x) / far * 350), z = math.floor(base.z + (rally.z - base.z) / far * 350) })
        busy_until[id] = me.tick + 10 * SECOND
        return
    end
    if is_commander and open_game(builder, menu) then return end
    -- The commander builds six times as fast as a factory does alone, so the
    -- first builders come out of it with the commander's help.
    if is_commander and not hard() and counts.plant > 0 and count_of(builders) < 2 and me.tick < 420 * SECOND
        and num(me.energy) > num(me.energy_storage) * 0.25 and help_a_plant(builder) then
        helping[id] = true
        busy_until[id] = me.tick + 5 * SECOND
        return
    end
    -- With metal to burn it is energy that runs out: every other builder sees to
    -- power until the factories can all run at once.
    if rich_start and num(me.metal) > 1000 and (is_commander or id % 2 == 0)
        and energy_income() < 60 * (counts.plant + 1) and num(me.energy) < num(me.energy_storage) * 0.7
        and try_energy(builder, menu) then return end
    if not is_commander and hard() and more.help_gantry(builder) then
        helping[id] = true
        busy_until[id] = me.tick + 20 * SECOND
        return
    end
    if not is_commander and hard() and num(me.energy) > num(me.energy_storage) * 0.15
        and more.settle(builder, menu) then return end
    if is_commander and hard() and not air_war and counts.plant > 0 and not commander_hurt() then
        -- Metal piling up while the power runs out: more metal is no use then.
        -- And power keeps step with the extractors, two of it to every five of them.
        if ((num(me.energy) < num(me.energy_storage) * 0.35 and num(me.metal) > num(me.metal_storage) * 0.35)
            or (counts.energy < 1 + counts.mex * 0.4 and num(me.metal) > 250 and num(me.energy) < num(me.energy_storage) * 0.6))
            and try_energy(builder, menu) then return end
        if try_mex(builder, menu, reach) then return end
        if not more.building_time() and metal_floating() and try_plant(builder, menu) then return end
        if not more.building_time() and more.lend_a_hand(builder, more.worth_helping()) then
            helping[id] = true
            busy_until[id] = me.tick + 5 * SECOND
            return
        end
    end
    if counts.mex < 3 and try_mex(builder, menu, reach) then return end
    if counts.energy < 2 and try_energy(builder, menu) then return end
    if working_plants() + plant_orders_now() == 0 and try_plant(builder, menu) then return end
    -- Early on the commander sees to power while the first builders claim metal.
    if not is_commander and hard() and more.try_fusion(builder, menu) then return end
    if not is_commander and hard() and not air_war and more.try_vehicles(builder, menu) then return end
    if not is_commander and hard() and more.try_bertha(builder, menu) then return end
    if not is_commander and hard() and more.try_beam(builder, menu) then return end
    if not is_commander and hard() and more.try_pad(builder, menu) then return end
    if not is_commander and hard() and more.try_gantry(builder, menu) then return end
    if not is_commander and menu.silo and more.nukes and hard() and more.try_silo(builder, menu.silo) then return end
    if not is_commander and counts.mex < 9 and num(me.energy) > num(me.energy_storage) * 0.3
        and try_mex(builder, menu, 3000) then return end
    if not is_commander and hard() and more.help_big(builder) then
        helping[id] = true
        busy_until[id] = me.tick + 15 * SECOND
        return
    end
    -- After that a third of the builders go on until the metal at home is taken.
    if not is_commander and hard() and counts.mex >= 9 and not metal_map() then
        local open, going = more.home_metal()
        if open > 0 and going < math.max(1, math.ceil(count_of(builders) / 3)) and try_mex(builder, menu, 3000) then return end
    end
    if (counts.mex >= math.min(4, math.floor(#spots / 3)) or metal_map()) and counts.energy >= 3
        -- Guns this side of a working economy cost the game, unless it is being shot at.
        and (metal_income() >= (easy() and 8 or 12) or #hits > 0 or rich_start)
        and try_defence(builder, menu, is_commander and reach or 3000) then return end
    -- Energy running over while there is no metal: a converter costs no metal
    -- and makes some of what would be lost.
    if counts.plant > 0 and counts.mex >= 3 and num(me.energy) > num(me.energy_storage) * (more.scarce() and 0.7 or 0.9)
        and num(me.metal) < num(me.metal_storage) * 0.5 and try_maker(builder, menu) then return end
    if better_mine(menu) and try_better_mine(builder, menu) then return end
    if not is_commander and try_advanced(builder, menu) then return end
    if not is_commander and counts.plant > 0 and metal_income() >= 15 and try_geo(builder, menu, 2600) then return end
    if not (is_commander and hard()) and try_radar(builder, menu) then return end
    if not is_commander and counts.mex >= 6 and try_wreck(builder, 1000, alive(more.medic.unit) and 1300 or nil) then
        busy_until[id] = me.tick + 4 * SECOND
        return
    end
    if not is_commander and try_air_plant(builder, menu) then return end
    if energy_short() and try_energy(builder, menu) then return end
    if not is_commander and counts.mex >= 9 and help_aircraft(builder) then
        helping[id] = true
        busy_until[id] = me.tick + 25 * SECOND
        return
    end
    if counts.plant > 0 and is_commander and try_maker(builder, menu) then return end
    if try_store(builder, menu) then return end
    -- Metal piling up is metal wasted: more factories before more mines.
    if metal_floating() then
        if help_a_build(builder, is_commander and reach or 1500) then
            helping[id] = true
            busy_until[id] = me.tick + 10 * SECOND
            return
        end
        if try_plant(builder, menu) then return end
        -- Everything is ordered and there is still metal over: half the
        -- builders speed up the factories.
        if counts.plant > 0 and not is_commander and not hard() and id % 2 == 0 and help_a_plant(builder) then
            helping[id] = true
            busy_until[id] = me.tick + 20 * SECOND
            return
        end
    end
    -- A long walk for metal is worth it for two builders in three. The third
    -- grows the economy at home, with converters and the power to run them.
    if not is_commander and id % 3 == 2 and counts.builder > 2 then reach = 3000 end
    if try_mex(builder, menu, reach) then return end
    if counts.plant > 0 and try_maker(builder, menu) then return end
    if try_plant(builder, menu) then return end
    if counts.plant > 1 and #menu.makers > 0 and energy_income() < 2500 and id % 3 == 2
        and overflow < 40 and num(me.metal) > 150 and try_energy(builder, menu) then return end
    if metal_floating() and not crowded(0.7) and try_energy(builder, menu) then return end
    -- Power first: helping a factory only spends the same metal sooner.
    if hard() and num(me.energy) < num(me.energy_storage) * 0.95 and not crowded(0.7) and try_energy(builder, menu) then return end
    -- With metal to spare the commander builds rather than stand by a factory.
    -- Without, what it builds would only take the metal the army is made of.
    if is_commander and hard() and counts.plant > 0 and not crowded(0.8) and num(me.metal) > num(me.metal_storage) * 0.4 then
        if try_energy(builder, menu) then return end
        if try_defence(builder, menu, 900) then return end
    end
    if is_commander and hard() and not more.building_time() and more.lend_a_hand(builder, 250) then
        helping[id] = true
        busy_until[id] = me.tick + 5 * SECOND
        return
    end
    if is_commander and hard() and try_wreck(builder, 500) then
        busy_until[id] = me.tick + 4 * SECOND
        return
    end
    if not is_commander and hard() then
        -- One builder a step thinks this far, and not again for a while when
        -- there was nothing: every place it tries costs time.
        if more.made_tick ~= me.tick then
            more.made_tick = me.tick
            if not more.make_something(builder, menu) then busy_until[id] = me.tick + 8 * SECOND end
        end
        return
    end
    if help_a_plant(builder) then
        helping[id] = true
        busy_until[id] = me.tick + 20 * SECOND
        return
    end
    if is_commander and help_a_build(builder, 1500) then
        helping[id] = true
        busy_until[id] = me.tick + 10 * SECOND
    end
end

local function constructors_wanted()
    if easy() then return 2 end
    return (alive(more.medic.unit) and 1 or 0) + math.min(hard() and 10 or 6, 2 + (rich_start and 2 or 0) + counts.plant + math.floor(metal_income() / 6))
end

-- Fighters to meet the aircraft the enemy has, and bombers for the rest.
local function produce_plane(plant, menu)
    local fighters, bombers = 0, 0
    for id in pairs(planes) do
        if roles[id] == "fighter" then fighters = fighters + 1 else bombers = bombers + 1 end
    end
    if more.air and hard() and fighters + bombers >= more.light_limit then return end
    local role
    -- One aircraft to four on the ground, and none while metal is short.
    local soldiers = count_of(army) + count_of(reserve)
    if num(me.metal) < 150 or fighters + bombers >= math.max(8, soldiers / 4) then return end
    if enemy_aircraft > 0 and fighters < math.min(6, math.ceil(enemy_aircraft * 0.5)) and fighters * 2 <= bombers then role = "fighter"
    elseif bombers < (hard() and 12 or 6) then role = "bomber" end
    if role == nil then return end
    local best
    for index = 1, #menu.air do
        local record = menu.air[index]
        if role_of(record) == role and (best == nil
            or field(record, "buildcostmetal") > field(best, "buildcostmetal")) then best = record end
    end
    if best ~= nil then plant:queue(best) end
end

-- How many of each part are standing, those that wait and those that fight.
local function tally_roles()
    local tally, all = { front = 0, support = 0, sky = 0 }, 0
    for _, group in ipairs({ reserve, army, guards }) do
        for id in pairs(group) do
            local role = roles[id]
            if role ~= nil and tally[role] ~= nil then tally[role] = tally[role] + 1 end
            all = all + 1
        end
    end
    return tally, all
end

-- Build a single flying constructor to unlock the advanced factory. Once
-- operational, concentrate air production there and leave the ground army alone.
function more.build_wing(plant, menu)
    if menu.fighter then
        local fighters, ships = 0, 0
        for _, member in pairs(more.wing) do
            if alive(member.unit) then
                if member.role == "fighter" then fighters = fighters + 1 else ships = ships + 1 end
            end
        end
        -- One of these takes as much energy as eight tanks. The first attack is
        -- paid for even when energy is low, the rest only from what is spare.
        local spare = fighters < more.push and 0.05 or 0.3
        if num(me.metal) < 150 or num(me.energy) < num(me.energy_storage) * spare then return true end
        local limit = metal_income() >= 45 and 36 or 24
        if menu.gunship and fighters >= more.push and ships < math.min(6, math.floor(fighters / 4)) then
            plant:queue(menu.gunship)
        elseif fighters < limit then plant:queue(menu.fighter) end
        return true
    end
    if not menu.air_builder then return false end
    if more.yards() == 0 and not alive(more.engineer) and me.tick >= (more.engineer_after or 0)
        and more.air_ready() and more.air_yard(menu.air_builder) then
        if plant:queue(menu.air_builder) == true then
            more.engineer_after = me.tick + 90 * SECOND
            return true
        end
    end
    return false
end

-- Chooses what a free factory builds next.
-- The first factory of each kind makes two builders before anything else.
more.starters = {}
function more.start_builders(plant, menu)
    local record = menu.constructors[1] or menu.air_builder
    if record == nil or crowded(0.9) then return false end
    local name = more.name(plant.type)
    local entry = more.starters[name]
    if entry == nil or (entry.left > 0 and entry.plant.id ~= plant.id and not alive(entry.plant)) then
        entry = { plant = plant, left = entry and entry.left or 2 }
        more.starters[name] = entry
    end
    -- With two about already the next kind of factory makes its own after the first attack.
    if waves == 0 and counts.builder >= 2 and not rich_start and me.tick < 600 * SECOND then return false end
    if entry.plant.id ~= plant.id or entry.left <= 0 or plant:queue(record) ~= true then return false end
    entry.left = entry.left - 1
    counts.builder = counts.builder + 1
    if DEBUG then print("first builders: " .. name .. " makes " .. more.name(record)) end
    return true
end

local function produce(plant)
    if not free(plant) then return end
    -- Somebody still stands on the floor, behind where the next one is built:
    -- that one would shut him in. He walks out first.
    local held = hard() and more.floor[plant.id]
    if held and me.tick - held.tick >= (held.back and 5 or 15) * SECOND then return end
    local menu = plant_menu(plant.type)
    if hard() and more.name(plant.type) == "CORGANT" then
        more.gantry = plant
        return more.feed_gantry(plant)
    end
    if hard() and more.start_builders(plant, menu) then return end
    if more.air and hard() and more.build_wing(plant, menu) then return end
    if more.air and hard() and air_war and menu.air_builder and #menu.combat > 0
        and not menu.fighter and counts.builder >= 2 then
        return produce_plane(plant, {air = menu.combat})
    end
    if air_plants[plant.id] ~= nil then return produce_plane(plant, menu) end
    -- An advanced factory makes two of its own builders first: only they can
    -- build the better extractors and the big power plants.
    if metal_income() >= 25 and #menu.constructors > 0 and better_mine(builder_menu(menu.constructors[1]))
        and (me:unit_count_of(menu.constructors[1]) or 0) < (hard() and 2 or 1) then
        if plant:queue(menu.constructors[1]) == true then
            counts.builder = counts.builder + 1
            return
        end
    end
    -- Fighters only, once the first two builders are out, until the first attack.
    local early = hard() and not rich_start and waves == 0 and counts.builder >= 2 and me.tick < 600 * SECOND
    if #menu.constructors > 0 and not early and not crowded(0.85) and counts.builder < constructors_wanted() then
        local fighting = count_of(reserve) + count_of(army)
        local first = (hard() and 3 or 2) + (rich_start and 2 or 0)
        if counts.builder < first or (metal_floating() and not rich_start) or fighting >= 3 * (counts.builder - first + 1) then
            if plant:queue(menu.constructors[1]) == true then
                counts.builder = counts.builder + 1
                return
            end
        end
    end
    local list = menu.combat
    if #list == 0 then return end
    -- Cheap units while the income is small, the stronger ones as it grows.
    local income = metal_income()
    local allowed = 0
    for index = 1, #list do
        if field(list[index], "buildcostmetal") <= 90 + income * 55 then allowed = index end
    end
    if allowed == 0 then allowed = 1 end
    -- The best fighters for the metal, and a few that watch the sky: more of
    -- those once the enemy has aircraft.
    local tally, all = tally_roles()
    local wanted = "front"
    if tally.sky < math.min(all * 0.25, all * 0.06 + enemy_aircraft * 0.5) then wanted = "sky" end
    if wanted == "front" then
        local best = more.pick(list, hard() and more.basic[more.name(plant.type)] == nil)
        if best ~= nil then
            plant:queue(best)
            return
        end
    end
    local fit = {}
    for index = 1, allowed do
        if role_of(list[index]) == wanted then fit[#fit + 1] = list[index] end
    end
    -- A unit far cheaper than this factory could make is no stand-in for a good one.
    if #fit > 0 and field(fit[#fit], "buildcostmetal") >= field(list[allowed], "buildcostmetal") * 0.3 then
        local first = math.max(1, #fit - (crowded(0.8) and 0 or 2))
        plant:queue(fit[first + brain.random(#fit - first + 1) - 1])
        return
    end
    local low = math.max(1, allowed - 3)
    plant:queue(list[low + brain.random(allowed - low + 1) - 1])
end

-- Every living enemy unit, looked up again every three seconds.
local enemies = {}
local enemies_at = -1000
-- Targets that turned out to be out of reach (up a cliff, over water), left
-- alone for a while, and what each soldier was last sent after.
local out_of_reach = {}
local sent_after = {}

local function look_at_enemies()
    if me.tick - enemies_at < 3 * SECOND then return end
    enemies_at = me.tick
    enemies = {}
    local friends = {}
    local rows = me:players()
    for index = 1, #rows do
        if rows[index].allied == true then friends[rows[index].player] = true end
    end
    game.units:each(function(unit)
        if unit.alive == true and unit.owner ~= me.player and friends[unit.owner] ~= true and unit.type ~= nil then
            local x, z = at(unit)
            enemies[#enemies + 1] = { unit = unit, id = unit.id, x = x, z = z, flies = unit.type.canfly == true, record = unit.type }
        end
    end)
    more.seen = enemies
end
more.look_at_enemies = look_at_enemies

-- The nearest enemy worth walking to. Soldiers on the ground do not run after
-- aircraft: they shoot at what passes and carry on.
-- What shoots comes before what does not, but only close by: an army that
-- walks past everything harmless to get at the guns loses.
local CLOSE = 420
local function target_for(unit)
    look_at_enemies()
    local x, z = at(unit)
    local flier = unit.type ~= nil and unit.type.canfly == true
    local best, best_distance
    local armed, armed_distance
    for index = 1, #enemies do
        local enemy = enemies[index]
        if (flier or not enemy.flies) and (out_of_reach[enemy.id] or 0) <= me.tick then
            local d = distance2(x, z, enemy.x, enemy.z)
            if (best_distance == nil or d < best_distance) and alive(enemy.unit) then
                best, best_distance = enemy.unit, d
            end
            if d < CLOSE * CLOSE and enemy.record.canattack == true and (armed_distance == nil or d < armed_distance)
                and alive(enemy.unit) then
                armed, armed_distance = enemy.unit, d
            end
        end
    end
    return armed or best
end

local function send(unit)
    local target = target_for(unit)
    if target ~= nil then
        unit:attack(target)
        local x, z = at(unit)
        sent_after[unit.id] = { target = target, id = target.id, x = x, z = z, tick = me.tick, health = num(target.health_percent) }
    else
        unit:move(enemy_base)
        sent_after[unit.id] = nil
    end
end

-- A soldier that has got no nearer and done its target no harm in twenty
-- seconds cannot get at it. It is sent after something else, and so is
-- everybody who would have been sent there next.
local function stuck(unit)
    local entry = sent_after[unit.id]
    if entry == nil or me.tick - entry.tick < 20 * SECOND then return false end
    local x, z = at(unit)
    local health = alive(entry.target) and num(entry.target.health_percent) or 0
    if distance2(x, z, entry.x, entry.z) < 96 * 96 and health >= entry.health and health > 0 then
        out_of_reach[entry.id] = me.tick + 120 * SECOND
        return true
    end
    entry.x, entry.z, entry.tick, entry.health = x, z, me.tick, health
    return false
end

-- The support sets off a little after the front, so as not to arrive first.
local follow = {}

local function launch_wave()
    for id, unit in pairs(reserve) do
        if alive(unit) then
            army[id] = unit
            if roles[id] == "front" or roles[id] == nil then send(unit)
            else follow[id] = me.tick + 6 * SECOND end
        end
    end
    reserve = {}
    waves, last_wave = waves + 1, me.tick
end

local function review_army()
    local waiting = count_of(reserve)
    local late = me.tick - last_wave > (hard() and 150 or 240) * SECOND
    -- A handful sent because time is up only feeds the enemy's guns: once the
    -- game is under way a wave is at least half of what it should be.
    local few = hard() and waves >= 3 and math.max(5, math.floor(wave_size() / 2)) or 5
    if waiting >= wave_size() or (waiting >= few and late and waves > 0) then launch_wave() end
    local asked = 0
    for id, unit in pairs(army) do
        if not alive(unit) then
            army[id], sent_after[id], follow[id] = nil, nil, nil
        elseif follow[id] ~= nil then
            if follow[id] <= me.tick then
                follow[id] = nil
                send(unit)
            end
        elseif asked < 40 and (free(unit) or stuck(unit)) then
            send(unit)
            asked = asked + 1
        end
    end
end

-- The guards walk up and down the front line instead of standing about.
-- Units on patrol go for whatever comes into sight. Those waiting for the
-- next wave gather in one place, or the wave would set out in dribs and drabs.
-- On Hard the next wave waits among the guns of the front line, where it is of
-- use while it waits.
function more.muster_at(unit)
    if not hard() or air_war or #front == 0 then return rally end
    local post = front[unit.id % #front + 1]
    return { x = math.floor(post.x + (base.x - post.x) * 0.12), z = math.floor(post.z + (base.z - post.z) * 0.12) }
end

function more.muster(unit)
    local place_to_be = more.muster_at(unit)
    if place_to_be ~= nil then unit:move(place_to_be) end
end

-- Those left standing somewhere else after a fight go back to it.
function more.regroup()
    if not hard() or air_war or me.tick < (more.regroup_after or 0) then return end
    more.regroup_after = me.tick + 10 * SECOND
    for _, unit in pairs(reserve) do
        if alive(unit) and free(unit) then
            local x, z = at(unit)
            local to = more.muster_at(unit)
            if to ~= nil and distance2(x, z, to.x, to.z) > 350 * 350 then unit:move(to) end
        end
    end
end

local patrol_from = 0
local function patrol(unit)
    if #front == 0 then
        if rally ~= nil then unit:move(rally) end
        return
    end
    -- Left end, middle, right end and back; not all start at the same one.
    local route = { front[2] or front[1], front[1], front[3] or front[1], front[1] }
    patrol_from = patrol_from % #route + 1
    for step_on = 0, #route - 1 do
        local post = route[(patrol_from + step_on - 1) % #route + 1]
        unit:patrol({ x = post.x, z = post.z }, step_on > 0)
    end
end

local function mind_guards()
    if me.tick % (2 * SECOND) >= STEP then return end
    local asked = 0
    for id, unit in pairs(guards) do
        if not alive(unit) then guards[id] = nil
        elseif asked < 12 and (busy_until[id] or 0) <= me.tick and free(unit) then
            patrol(unit)
            asked = asked + 1
        end
    end
end

local function guards_wanted()
    -- Until the first wave has left the whole army is at home. Soldiers kept
    -- back before that cost the race for the metal.
    if waves == 0 then return 0 end
    if easy() then return 2 end
    return math.min(hard() and 6 or 4, 1 + waves)
end

-- Bombers go out together, at what the enemy can least spare and has least
-- cover over. Fighters fly over the base until there is something to shoot.
local strike
local striking = false
local strike_off = {}   -- targets the bombers failed to bring down

local function strike_target()
    look_at_enemies()
    local cover = {}
    for index = 1, #enemies do
        local enemy = enemies[index]
        if enemy.record.canattack == true and enemy.record.canfly ~= true then
            local role = structure(enemy.record) and gun_kind(enemy.record) or role_of(enemy.record)
            if role == "air" or role == "sky" then cover[#cover + 1] = enemy end
        end
    end
    local best, best_score
    for index = 1, #enemies do
        local enemy = enemies[index]
        local record = enemy.record
        -- Ships and stragglers on foot too, once there is not much else left.
        if (structure(record) or (#enemies <= 25 and not enemy.flies)) and alive(enemy.unit)
            and (strike_off[enemy.id] or 0) <= me.tick then
            -- What the soldiers cannot get at is left to the bombers.
            local score = (out_of_reach[enemy.id] or 0) > me.tick and 3 or 0
            if record.builder == true then score = score + 3
            elseif energy_output(record) > 0 then score = score + math.min(4, 2 + energy_output(record) / 100)
            elseif is_mex(record) then score = score + 2.5
            elseif record.canattack == true then score = score + 1.5 end
            for other = 1, #cover do
                if distance2(enemy.x, enemy.z, cover[other].x, cover[other].z) < 650 * 650 then score = score - 1 end
            end
            -- The next one is close to the last.
            local from = strike or base
            score = score - math.sqrt(distance2(enemy.x, enemy.z, from.x, from.z)) / 2500
            if best_score == nil or score > best_score then best, best_score = enemy, score end
        end
    end
    return best
end

-- Aircraft at home fly round the base, well out, so that whatever comes is
-- seen early, and go for it.
-- On patrol one that is hurt flies to a repair pad by itself, and back.
function more.fly_round(plane)
    patrol_from = patrol_from % 6 + 1
    local wide = plane.type.builder == true and 350 or 850
    for step_on = 0, 5 do
        local turn = (patrol_from + step_on) * math.pi / 3
        local x = math.max(96, math.min(num(game.map.world_width) - 96, base.x + math.cos(turn) * wide))
        local z = math.max(96, math.min(num(game.map.world_height) - 96, base.z + math.sin(turn) * wide))
        plane:patrol({ x = math.floor(x), z = math.floor(z) }, step_on > 0)
    end
end

-- No aircraft sits on the ground. The one that may is badly hurt, has no pad to
-- go to, and is down in the base for a builder to mend. It goes up again when it
-- is whole, when there is a pad, or when nobody comes.
more.pads, more.hurt, more.unhelped = {}, {}, {}
function more.pad_count()
    local n = 0
    for id, pad in pairs(more.pads) do
        if alive(pad) then n = n + 1 else more.pads[id] = nil end
    end
    return n
end

function more.mend(plane)
    local x, z = at(plane)
    local best, best_d
    for id, builder in pairs(builders) do
        if alive(builder) and builder.type.canfly ~= true and not more.is_medic(id) and more.settlers[id] == nil then
            local bx, bz = at(builder)
            local d = distance2(x, z, bx, bz)
            if d < 1000 * 1000 and (best == nil or d < best_d) then best, best_d = builder, d end
        end
    end
    if best == nil or best:repair(plane) ~= true then return nil end
    helping[best.id], busy_until[best.id] = nil, me.tick + 20 * SECOND
    return best
end

function more.mind_the_ground()
    if base == nil or not hard() then return end
    local pads = more.pad_count()
    local up, down = 0, 0
    me:each_unit(function(unit)
        local record = unit.type
        if record == nil or record.canfly ~= true or unit.finished == false or not alive(unit) then return end
        local id, health = unit.id, num(unit.health_percent)
        local hurt = more.hurt[id]
        if hurt ~= nil then
            if pads > 0 or health >= 95 or me.tick > hurt.till then
                more.hurt[id] = nil
                more.unhelped[id] = health < 95 and me.tick + 120 * SECOND or nil
                if DEBUG then print(string.format("MENDED %s from %.0f to %.0f by %s pads %d", tostring(unit.type_name), hurt.first, health, tostring(hurt.by and hurt.by.type_name), pads)) end
                more.fly_round(unit)
            else
                down = down + 1
                if health > hurt.health + 1 then hurt.health, hurt.till = health, me.tick + 40 * SECOND end
                -- Only once it is down: one in the air cannot be mended.
                if unit:head_order() == "VTOL_Standby" then
                    if hurt.landed == nil then hurt.landed, hurt.till = true, me.tick + 50 * SECOND end
                    if not alive(hurt.by) or free(hurt.by) then hurt.by = more.mend(unit) end
                end
            end
            return
        end
        if pads == 0 and health < 50 and record.builder ~= true and (more.unhelped[id] or 0) <= me.tick
            and me.tick > (more.mended or 0) then
            more.mended = me.tick + 3 * SECOND
            local x, z = math.floor(base.x + (id % 5 - 2) * 60), math.floor(base.z + (id % 3 - 1) * 60)
            more.hurt[id] = { x = x, z = z, health = health, first = health, till = me.tick + 120 * SECOND }
            unit:move({ x = x, z = z })
            down = down + 1
            return
        end
        local kind, _, idle = unit:head_order()
        if DEBUG and kind == "VTOL_Landing" then print("ONPAD " .. tostring(unit.type_name) .. " " .. id .. " health " .. math.floor(health)) end
        if kind == nil or idle == true or kind == "Park" then
            down = down + 1
            if DEBUG then local x, z = at(unit) print(string.format("SAT %s %s kind %s idle %s at %.0f,%.0f", tostring(unit.type_name), id, tostring(kind), tostring(idle), x, z)) end
            more.fly_round(unit)
        else up = up + 1 end
    end)
    if DEBUG and up + down > 0 and me.tick % (10 * SECOND) < STEP then
        print("AIR up " .. up .. " down " .. down .. " hurt " .. (next(more.hurt) and 1 or 0) .. " pads " .. pads)
    end
end

-- A pad to mend them on, once there are a few, and a second for many.
function more.try_pad(builder, menu)
    if menu.pad == nil or not hard() or crowded(0.9) or me.tick < (more.pad_after or 0) then return false end
    local n = count_of(planes)
    for _, member in pairs(more.wing) do if alive(member.unit) then n = n + 1 end end
    if DEBUG and me.tick % 900 < STEP then print("PADWANT planes " .. n .. " have " .. more.pad_count() .. " metal " .. math.floor(num(me.metal)) .. " short " .. tostring(energy_short())) end
    if more.pad_count() >= (n >= 14 and 2 or ((n >= 3 or next(more.hurt) ~= nil) and 1 or 0)) then return false end
    if num(me.metal) < field(menu.pad, "buildcostmetal") * 0.6 or energy_short() then return false end
    for _, unit in ipairs(more.going_up()) do
        if alive(unit) and unit.type ~= nil and unit.type.isairbase == true then return false end
    end
    if not place_loose(builder, menu.pad) then
        more.pad_after = me.tick + 10 * SECOND
        return false
    end
    more.pad_after = me.tick + 60 * SECOND
    return true
end

local function mind_planes()
    if me.tick % (2 * SECOND) >= STEP or next(planes) == nil then return end
    if more.air and hard() then more.small_sortie() return end
    local bombers = {}
    for id, plane in pairs(planes) do
        if not alive(plane) then planes[id] = nil
        elseif roles[id] == "bomber" then bombers[#bombers + 1] = plane end
    end
    look_at_enemies()
    -- Enemy aircraft over this side of the map are the fighters' business.
    local intruder, nearest
    for index = 1, #enemies do
        local enemy = enemies[index]
        if enemy.flies and alive(enemy.unit) then
            local d = distance2(enemy.x, enemy.z, base.x, base.z)
            if d < 2200 * 2200 and (nearest == nil or d < nearest) then intruder, nearest = enemy.unit, d end
        end
    end
    for id, plane in pairs(planes) do
        if roles[id] == "fighter" then
            local entry = sent_after[id]
            local busy = entry ~= nil and alive(entry.target)
            if not busy then
                sent_after[id] = nil
                if intruder ~= nil then
                    plane:attack(intruder)
                    sent_after[id] = { target = intruder }
                elseif free(plane) or entry ~= nil then more.fly_round(plane) end
            end
        end
    end
    if #bombers == 0 then striking = false return end
    -- They wait until there are enough of them, more for each attack made, and
    -- come home when a third are left.
    local enough = math.min(12, 6 + more.strikes)
    if not striking and #bombers < enough then
        for index = 1, #bombers do
            if free(bombers[index]) then more.fly_round(bombers[index]) end
        end
        return
    end
    if not striking then more.strikes, striking = more.strikes + 1, true end
    if #bombers < math.max(2, enough / 3) then
        striking, strike = false, nil
        for index = 1, #bombers do more.fly_round(bombers[index]) end
        return
    end
    if strike == nil or not alive(strike.unit) or me.tick > strike.till then
        if strike ~= nil and alive(strike.unit) then strike_off[strike.id] = me.tick + 120 * SECOND end
        local target = strike_target()
        if target == nil then return end
        strike = { unit = target.unit, id = target.id, x = target.x, z = target.z, till = me.tick + 60 * SECOND, sent = {} }
        if DEBUG then print("strike by " .. #bombers .. " at " .. tostring(target.record.unitname)) end
    end
    for index = 1, #bombers do
        local plane = bombers[index]
        if strike.sent[plane.id] == nil or free(plane) then
            plane:attack(strike.unit)
            strike.sent[plane.id] = true
        end
    end
end

-- Rank stationary targets around the nearest hostile start. A factory,
-- fusion plant or heavy gun is worth more than a disposable outer wall.
function more.priority(enemy, air)
    local record = enemy.record
    if enemy.flies or not structure(record) or not alive(enemy.unit) then return nil end
    local distance = distance2(enemy.x, enemy.z, enemy_base.x, enemy_base.z)
    local score
    if more.heavy[more.name(record)] then score = 95
    elseif record.builder == true then score = 100
    elseif energy_output(record) >= 300 then score = 110
    elseif record.canattack == true then
        score = air and gun_kind(record) == "air" and 120 or 70
    elseif is_mex(record) then score = 55
    elseif energy_output(record) > 0 then score = 50
    elseif is_radar(record) then score = 40
    else return nil end
    if distance <= 1200 * 1200 then score = score + 150 end
    return score - math.sqrt(distance) / 100
end

-- Give the engine a chance to aim. A surviving target whose health never
-- drops may be behind a hill. Try another for a minute before returning.
function more.fire_batteries()
    look_at_enemies()
    for id, gun in pairs(more.batteries) do
        if not alive(gun.unit) then
            more.batteries[id] = nil
        else
            if alive(gun.target) and me.tick >= gun.check then
                local health = num(gun.target.health)
                if health >= gun.health then
                    gun.skip, gun.retry = gun.target.id, me.tick + 60 * SECOND
                end
                gun.health, gun.check = health, me.tick + 30 * SECOND
            end
            local best, score
            for _, enemy in ipairs(enemies) do
                local value = more.priority(enemy, false)
                if value and (not score or value > score) and
                    (enemy.id ~= gun.skip or me.tick >= gun.retry) and gun.unit:reaches(enemy.unit.position) then
                    best, score = enemy, value
                end
            end
            if best and (gun.id ~= best.id or not alive(gun.target)) then
                if gun.unit:attack(best.unit) ~= false then
                    gun.target, gun.id = best.unit, best.id
                    gun.health, gun.check = num(best.unit.health), me.tick + 30 * SECOND
                end
            elseif not best and gun.target then
                gun.unit:stop()
                gun.target, gun.id = nil, nil
            end
        end
    end
end

-- Keep orders stable across scans so that a patrol can complete its circuit.
function more.assign(member, enemy)
    if enemy then
        if member.target ~= enemy.id or free(member.unit) then
            if member.unit:attack(enemy.unit) ~= false then member.target = enemy.id end
        end
    elseif member.target or free(member.unit) then
        more.fly_round(member.unit)
        member.target = nil
    end
end

function more.can_strafe(plane)
    for slot = 1, 3 do
        local name = plane.type["weapon" .. slot]
        local weapon = type(name) == "string" and name ~= "" and weapons[name] or nil
        if weapon and weapon.toairweapon ~= true and weapon.waterweapon ~= true then return true end
    end
    return false
end

-- Ordinary aircraft attack in short sorties. Lock the roster at launch so
-- replacements from parallel factories cannot turn a raid into a mass attack.
more.light = {}
function more.small_sortie()
    look_at_enemies()
    local available, enemy_plane, nearest = {}, nil, nil
    for _, e in ipairs(enemies) do
        if e.flies and alive(e.unit) then
            local d = distance2(e.x, e.z, base.x, base.z)
            if d < 1800 * 1800 and (not nearest or d < nearest) then enemy_plane, nearest = e, d end
        end
    end
    for id, plane in pairs(planes) do
        if not alive(plane) then
            planes[id], more.light[id] = nil, nil
        else
            more.light[id] = more.light[id] or { unit = plane }
            if more.can_strafe(plane) and more.hurt[id] == nil then available[#available + 1] = id end
        end
    end
    local sortie = more.sortie
    if sortie then
        local survivors = 0
        for id in pairs(sortie.roster) do if planes[id] then survivors = survivors + 1 end end
        if not alive(sortie.target.unit) or me.tick >= sortie.till or survivors < 2 then
            if alive(sortie.target.unit) then strike_off[sortie.target.id] = me.tick + 60 * SECOND end
            more.sortie, more.rest = nil, me.tick + 15 * SECOND
            sortie = nil
        end
    end
    if not sortie and #available >= 3 and me.tick >= (more.rest or 0) then
        local target = strike_target()
        if target then
            table.sort(available)
            sortie = { target = target, roster = {}, till = me.tick + 60 * SECOND }
            for i = 1, math.min(#available, more.light_limit) do sortie.roster[available[i]] = true end
            more.sortie = sortie
        end
    end
    for id, member in pairs(more.light) do
        local target = sortie and sortie.roster[id] and sortie.target or nil
        if roles[id] == "fighter" and enemy_plane then target = enemy_plane end
        if more.hurt[id] == nil then more.assign(member, target) else member.target = nil end
    end
end

function more.fly_wing()
    look_at_enemies()
    local fighters, ships = {}, {}
    for id, member in pairs(more.wing) do
        if not alive(member.unit) then more.wing[id] = nil
        elseif more.hurt[id] ~= nil then member.target = nil
        elseif member.role == "fighter" then fighters[#fighters + 1] = member
        else ships[#ships + 1] = member end
    end
    table.sort(fighters, function(a,b) return a.unit.id < b.unit.id end)
    local raid, raid_score, main, main_score, intruder, danger, surface, nearest
    local cover = {}
    for _, e in ipairs(enemies) do
        if alive(e.unit) then
            local d = distance2(e.x, e.z, base.x, base.z)
            if d < 1250 * 1250 and e.record.canattack == true then
                if not e.flies and (not nearest or d < nearest) then surface, nearest = e, d end
                local priority = (e.flies and 2 or 1) - d / (1250 * 1250)
                if not danger or priority > danger then intruder, danger = e, priority end
            end
            if not e.flies and e.record.canattack == true and
                (gun_kind(e.record) == "air" or role_of(e.record) == "sky") then
                cover[#cover + 1] = e
            end
            local score = more.priority(e, true)
            if score and (not main_score or score > main_score) then main, main_score = e, score end
        end
    end
    -- Only check cover around the closest economic outpost.
    if #ships >= 3 and not intruder then
        for _, e in ipairs(enemies) do
            if not e.flies and alive(e.unit) and (is_mex(e.record) or e.record.builder == true)
                and distance2(e.x, e.z, enemy_base.x, enemy_base.z) > 1200 * 1200 then
                local d = distance2(e.x, e.z, base.x, base.z)
                if not raid_score or d < raid_score then raid, raid_score = e, d end
            end
        end
        if raid then
            for _, aa in ipairs(cover) do
                if distance2(raid.x, raid.z, aa.x, aa.z) < 750 * 750 then raid = nil break end
            end
        end
    end
    for _, ship in ipairs(ships) do
        if intruder then more.assign(ship, surface)
        else more.assign(ship, raid) end
    end

    -- Hold two at home. Retreat on heavy losses, a home alarm or a long
    -- attack, then rebuild before committing to the next push.
    if more.until_tick and (intruder or not main or #fighters <= more.retreat or me.tick >= more.until_tick) then
        more.until_tick, more.next_push = nil, me.tick + 45 * SECOND
    end
    if not more.until_tick and not intruder and main and #fighters >= more.push and me.tick >= (more.next_push or 0) then
        more.until_tick, more.retreat = me.tick + 90 * SECOND, more.keep + math.floor((#fighters - more.keep) / 2)
        if DEBUG then print("air push by " .. #fighters .. " fighters at " .. tostring(main.record.unitname)) end
    end
    for index, fighter in ipairs(fighters) do
        local target = intruder
        if more.until_tick and index > more.keep then target = main end
        if target and not target.flies then
            if not more.can_strafe(fighter.unit) then target = nil end
        end
        more.assign(fighter, target)
    end
end

local function go_home()
    com.flee_to = { x = math.floor(base.x), z = math.floor(base.z) }
    commander:move(com.flee_to)
    com.fleeing_until = me.tick + 12 * SECOND
    busy_until[commander.id] = com.fleeing_until
end

-- What the commander sees of the enemy on the ground: how many fighters there are
-- round it, the nearest one, and where they stand on average.
function more.threat(x, z, reach)
    local n, sx, sz, near, near_d, king = 0, 0, 0, nil, nil, false
    for index = 1, #more.seen do
        local enemy = more.seen[index]
        if not enemy.flies and enemy.record.canattack == true and not structure(enemy.record) and alive(enemy.unit) then
            local d = distance2(x, z, enemy.x, enemy.z)
            if d < reach * reach then
                if enemy.record.commander == true then king = true end
                n, sx, sz = n + 1, sx + enemy.x, sz + enemy.z
                if near_d == nil or d < near_d then near, near_d = enemy, d end
            end
        end
    end
    if n == 0 then return 0 end
    return n, near, math.sqrt(near_d), math.floor(sx / n), math.floor(sz / n), king
end

function more.friends(x, z, reach)
    local n = 0
    for _, list in ipairs({ reserve, guards, army }) do
        for _, unit in pairs(list) do
            if alive(unit) then
                local ux, uz = at(unit)
                if distance2(x, z, ux, uz) < reach * reach then n = n + 1 end
            end
        end
    end
    return n
end

-- Away from where they are, not merely to the middle of the base: that may be
-- just where the fight is.
function more.fall_back(x, z, ex, ez)
    local far = math.max(math.sqrt(distance2(x, z, ex, ez)), 1)
    local tx = x + (x - ex) / far * 450 + (base.x - x) * 0.4
    local tz = z + (z - ez) / far * 450 + (base.z - z) * 0.4
    tx = math.max(80, math.min(num(game.map.world_width) - 80, tx))
    tz = math.max(80, math.min(num(game.map.world_height) - 80, tz))
    com.flee_to = { x = math.floor(tx), z = math.floor(tz) }
    commander:move(com.flee_to)
    com.fleeing_until = me.tick + 6 * SECOND
    busy_until[commander.id] = com.fleeing_until
    if DEBUG then print(string.format("commander falls back, health %.0f", num(commander.health_percent))) end
end

-- The commander's part in the defence. It goes to meet a few raiders near the
-- base while it is healthy and has the energy for several shots, and gets out
-- of the way of more than it can deal with. True when it has its orders.
function more.stand_or_go(x, z)
    if not hard() or air_war or me.tick < com.fleeing_until then return false end
    local n, near, d, ex, ez, king = more.threat(x, z, 650)
    if n == 0 then return false end
    com.alarm = me.tick
    local help = more.friends(x, z, 700) + guns_near(x, z, 500, "ground") + guns_near(x, z, 500, "air")
    local hurt = commander_hurt()
    if (hurt and me.tick - com.hit < 6 * SECOND) or (n > 5 + help * 1.5 and d < 400 and me.tick - com.hit < 4 * SECOND) then
        more.fall_back(x, z, ex, ez)
        return true
    end
    if hurt or king or d <= 220 or num(me.energy) < 1000 or n > 4 + help
        or distance2(near.x, near.z, base.x, base.z) > 900 * 900 then return false end
    commander:move({ x = math.floor(near.x), z = math.floor(near.z) })
    busy_until[commander.id] = me.tick + SECOND
    if DEBUG and me.tick >= (com.said or 0) then
        com.said = me.tick + 10 * SECOND
        print("commander goes to meet " .. n .. " of them")
    end
    return true
end

-- The D-gun shot on its way: what at, since when, and how often in vain.
-- Ordering it again makes the commander take aim anew, so one that is told
-- to fire twice a second never does. It gets SHOT_TIME for each shot.
local SHOT_TIME = 45
-- com.in_vain: unit id -> the tick until which it is not shot at.

-- Shoots what threatens the commander from close by. Returns true while it is
-- at it.
local function shoot_close(x, z)
    if com.shot ~= nil then
        if me.tick - com.shot.tick < SHOT_TIME then
            if alive(com.shot.target) then return true end
        elseif alive(com.shot.target) and com.shot.times >= 3 then
            -- Behind something, or too quick: get on with the work instead.
            com.in_vain[com.shot.id] = me.tick + 10 * SECOND
        end
    end
    look_at_enemies()
    local best, best_distance
    for index = 1, #enemies do
        local enemy = enemies[index]
        if not enemy.flies and enemy.record.commander ~= true and (com.in_vain[enemy.id] or 0) <= me.tick
            and alive(enemy.unit) then
            local ex, ez = at(enemy.unit)
            -- What shoots comes first.
            local d = distance2(x, z, ex, ez)
            if d <= 230 * 230 then
                if enemy.record.canattack ~= true then d = d + 230 * 230 end
                if best_distance == nil or d < best_distance then best, best_distance = enemy.unit, d end
            end
        end
    end
    if best == nil or num(me.energy) < 500 then
        -- Straight back to work.
        if com.shot ~= nil and me.tick >= com.fleeing_until then busy_until[commander.id] = 0 end
        com.shot = nil
        return false
    end
    if DEBUG then print("dgun at " .. more.name(best.type)) end
    commander:dgun(best)
    local again = com.shot ~= nil and com.shot.id == best.id
    com.shot = { target = best, id = best.id, tick = me.tick, times = again and com.shot.times + 1 or 1 }
    busy_until[commander.id] = me.tick + SHOT_TIME
    return true
end

-- The game takes every order away from a computer player's commander each time
-- it is hit, as 3.1c does. Without this it stands there, being shot, until its
-- time for the lost order has run out. Walking and shooting go on at once; work
-- is handed out again at the next step.
local function pick_up_orders()
    if not free(commander) then return end
    if com.shot ~= nil and me.tick - com.shot.tick < SHOT_TIME and alive(com.shot.target) then
        commander:dgun(com.shot.target)
    elseif me.tick < com.fleeing_until and com.flee_to ~= nil then
        commander:move(com.flee_to)
    else
        busy_until[commander.id] = 0
    end
end

-- Losing the commander can lose the game, so it shoots what comes close,
-- backs away from the other commander (whose blast would take it too), and
-- walks home when hurt or when it has strayed.
local function mind_commander()
    if not alive(commander) or base == nil then return end
    local x, z = at(commander)
    local away2 = distance2(x, z, base.x, base.z)
    look_at_enemies()
    for index = 1, #enemies do
        local enemy = enemies[index]
        if enemy.record.commander == true and alive(enemy.unit) then
            local ex, ez = at(enemy.unit)
            local d2 = distance2(x, z, ex, ez)
            if d2 <= 520 * 520 then
                if me.tick >= com.fleeing_until then
                    for _, guard in pairs(reserve) do
                        if alive(guard) then guard:attack(enemy.unit) end
                    end
                    if away2 > 200 * 200 then
                        go_home()
                    else
                        -- Already home: step directly away from it.
                        local far = math.max(math.sqrt(d2), 1)
                        com.flee_to = { x = math.floor(x + (x - ex) / far * 400), z = math.floor(z + (z - ez) / far * 400) }
                        commander:move(com.flee_to)
                        com.fleeing_until = me.tick + 8 * SECOND
                        busy_until[commander.id] = com.fleeing_until
                    end
                end
                return
            end
        end
    end
    if shoot_close(x, z) or more.stand_or_go(x, z) then return end
    if me.tick < com.fleeing_until then
        -- Back at work as soon as it is home, or when something is in the way.
        if away2 < 200 * 200 or free(commander) then com.fleeing_until, busy_until[commander.id] = 0, 0 end
        return
    end
    -- Hurt, it walks away from where it is being shot at. Once nobody shoots it
    -- goes on working: only its reach is shorter (see task).
    if commander_hurt() and me.tick - com.hit < 5 * SECOND and away2 > 350 * 350 then
        go_home()
    elseif counts.plant > 0 and away2 > 1100 * 1100 then
        go_home()
    end
end

local function step()
    if not prepare() then return end
    look_at_rising()
    if hard() then more.look_ahead() end
    more.mind_front()
    if hard() then more.mind_berthas() end
    if hard() and not air_war then
        if not more.sought and alive(commander) then
            more.sought = true
            for _, record in ipairs(builder_menu(commander.type).plants) do
                if more.basic[more.name(record)] == "vehicle" then more.start_search(commander, record, 750) end
            end
        end
        -- The site for the next one is looked for while there is time.
        if more.search == nil and counts.plant > 0 and me.tick >= (more.look_after or 0) and count_of(builders) > 0 then
            more.look_after = me.tick + 45 * SECOND
            local _, builder = next(builders)
            local menu = alive(builder) and builder_menu(builder.type) or nil
            local record = menu ~= nil and more.next_plant(menu) or nil
            if record ~= nil then
                -- With the store full and no room left near the middle, further out.
                local full = metal_floating()
                more.start_search(builder, record, full and 2400 or 1100)
                if full then more.look_after, more.search.wide = me.tick + 10 * SECOND, true end
            end
        elseif more.search ~= nil and more.search.done and me.tick > more.search.till then more.search = nil end
        more.look_outside(army, reserve, guards)
        more.go_on_searching()
    end
    more.regroup()
    more.survey()
    more.plan()
    if hard() then look_at_enemies() end
    if DEBUG and me.tick % 150 < STEP and alive(commander) and me.tick < 1300 * SECOND then
        local cx, cz = at(commander)
        local open, near = {}, 0
        for index = 1, #spots do
            local spot = spots[index]
            local d = math.sqrt(distance2(spot.x, spot.z, base.x, base.z))
            if d < 900 then
                near = near + 1
                if spot.held == nil then open[#open + 1] = string.format("%.0f,%.0f@%.0f r%.0f by%s%s", spot.x, spot.z, d, math.max(0, spot.retry - me.tick), tostring(spot.by), more.danger(spot.x, spot.z) and "D" or "") end
            end
        end
        local order, _, idle = commander:head_order()
        print(string.format("CMD %s idle %s at %.0f,%.0f base %.0f,%.0f metal %.0f/%.0f energy %.0f/%.0f plants %d near %d open %d: %s", tostring(order), tostring(idle), cx, cz, base.x, base.z,
            num(me.metal), num(me.metal_storage), num(me.energy), num(me.energy_storage), counts.plant, near, #open, table.concat(open, " ")))
    end
    if DEBUG and me.tick % 300 < STEP then
        local away, open = 0, more.home_metal()
        for _, unit in pairs(builders) do
            if alive(unit) then
                local x, z = at(unit)
                if not more.ours(x, z, 1.2) then away = away + 1 end
            end
        end
        if alive(more.medic.unit) then
            local x, z = at(more.medic.unit)
            local px, pz, out = more.medic_post()
            print(string.format("medic %.0f,%.0f post %d,%d %s order %s done %d wrecks %d", x, z, px, pz, out and "out" or "home", tostring(more.medic.unit:head_order()), more.medic.done or 0, #wrecks))
        end
        print("CHK away " .. away .. " open " .. open .. " builders " .. count_of(builders))
    end
    if alive(commander) then
        unstick(commander)
        task(commander, true)
    end
    more.pick_medic()
    for id, builder in pairs(builders) do
        if more.is_medic(id) then
            more.work_medic(builder)
        elseif alive(builder) then
            unstick(builder)
            task(builder, false)
        else
            builders[id], still[id] = nil, nil
        end
    end
    for id, plant in pairs(plants) do
        if alive(plant) then produce(plant) else plants[id] = nil end
    end
    drop_stale_yards()
    mind_makers()
    mind_plants()
    more.mind_leaving()
    mind_guns()
    review_army()
    mind_guards()
    mind_planes()
    if hard() and more.air then more.expand_air() end
    if me.tick % (2 * SECOND) < STEP then more.mind_the_ground() end
    if hard() and me.tick % (2 * SECOND) < STEP then
        if more.air and next(more.wing) then more.fly_wing() end
        if more.nukes then more.mind_silo() end
        if more.siege and next(more.batteries) then more.fire_batteries() end
    end
    mind_commander()
    if DEBUG and me.tick % (300 * SECOND) < STEP then
        local worth, fighters = 0, 0
        me:each_unit(function(unit)
            if unit.finished ~= false and unit.type.commander ~= true then
                local cost = field(unit.type, "buildcostmetal")
                worth = worth + cost
                if unit.type.canmove and unit.type.canattack then fighters = fighters + cost end
            end
        end)
        print(string.format("worth %d army %d income %.1f", worth, fighters, metal_income()))
        for _, who in ipairs({ "mine", "theirs" }) do
            local tally, names = {}, {}
            game.units:each(function(unit)
                if unit.alive == true and (unit.owner == me.player) == (who == "mine") then
                    local name = unit.type_name or "?"
                    if tally[name] == nil then tally[name] = 0 names[#names + 1] = name end
                    tally[name] = tally[name] + 1
                end
            end)
            table.sort(names)
            local parts = {}
            for _, name in ipairs(names) do parts[#parts + 1] = name .. " " .. tally[name] end
            print(who .. ": " .. table.concat(parts, ", "))
        end
    end
    if DEBUG and me.tick % (120 * SECOND) < STEP then
        local function show(label, unit)
            if not alive(unit) then return end
            local kind, a, idle = unit:head_order()
            print(string.format("  %s %s order=%s idle=%s busy_until=%s at %.0f,%.0f", label, tostring(unit.type_name), tostring(kind), tostring(idle), tostring(busy_until[unit.id]), num(unit.x), num(unit.z)))
        end
        show("commander", commander)
        for _, unit in pairs(builders) do show("builder", unit) end
        for _, unit in pairs(plants) do show("plant", unit) end
    end
    if DEBUG and me.tick % (60 * SECOND) < STEP then
        print(string.format("makers %d on %d stores %d overflow %.0f", #makers, makers_on, stores, overflow))
        print(string.format("mex %d energy %d plants %d(+%d) builders %d(%d) defence %d guards %d planes %d | metal %.0f/%.0f +%.1f | energy %.0f/%.0f +%.0f | reserve %d army %d waves %d",
            counts.mex, counts.energy, counts.plant, plant_orders_now(), counts.builder, count_of(builders), counts.defence, count_of(guards), count_of(planes),
            num(me.metal), num(me.metal_storage), metal_income(), num(me.energy), num(me.energy_storage), energy_income(),
            count_of(reserve), count_of(army), waves))
    end
end

local function spot_at(x, z)
    for index = 1, #spots do
        if math.abs(spots[index].x - x) < 40 and math.abs(spots[index].z - z) < 40 then return spots[index] end
    end
    return nil
end

-- A factory's front door is its south side. The kbot labs and some of the
-- advanced factories are open at the back too, and a unit sent straight to the
-- front leaves that way: into a rock or a wall behind the factory, with the next
-- one already being built in front of it. Every new unit walks out of the front
-- door first, and only then gets on with its orders.
more.leaving = {}
function more.step_out(unit, maker)
    if not hard() or not alive(maker) or maker.type == nil or not is_plant(maker.type) or unit.type.canfly == true then return end
    local px, pz = at(maker)
    local x, z = at(unit)
    if math.abs(x - px) > 48 or math.abs(z - pz) > 56 then return end
    more.leaving[unit.id] = { unit = unit, x = math.floor(px), z = math.floor(pz), after = 0, till = me.tick + 20 * SECOND }
    more.mind_leaving()
end

function more.mind_leaving()
    for id, going in pairs(more.leaving) do
        local unit = going.unit
        if not alive(unit) then more.leaving[id] = nil
        else
            local x, z = at(unit)
            if z > going.z + 80 or math.abs(x - going.x) > 80 or me.tick > going.till then
                more.leaving[id] = nil
                if guards[id] ~= nil then patrol(unit)
                elseif reserve[id] ~= nil or army[id] ~= nil then more.muster(unit)
                elseif builders[id] ~= nil then busy_until[id] = nil end
            elseif me.tick >= going.after then
                going.after = me.tick + 3 * SECOND
                unit:move({ x = going.x, z = going.z + 136 })
                if builders[id] ~= nil then busy_until[id] = me.tick + 5 * SECOND end
            end
        end
    end
end

function hooks.onUnitFinished(unit, maker)
    if maker ~= nil and stalled[maker.id] ~= nil then stalled[maker.id] = 0 end
    local record = unit.type
    if record == nil or unit.alive ~= true or kinds[unit.id] ~= nil then return end
    if record.commander == true then
        commander = unit
        return
    end
    local id = unit.id
    if record.isairbase == true and structure(record) then more.pads[id] = unit end
    if more.air and hard() and record.canfly == true and more.aircraft[more.name(record)] then
        kinds[id] = "plane"
        more.wing[id] = { unit = unit, role = more.aircraft[more.name(record)] }
        if base then more.fly_round(unit) end
        return
    end
    if more.air and hard() and record.canfly == true and record.builder == true
        and not alive(more.engineer) and more.air_yard(record) then
        more.engineer, kinds[id] = unit, "air engineer"
        if rally then unit:move(rally) end
        return
    end
    if more.air and hard() and record.canfly == true and record.canattack == true
        and not record.builder and role_of(record) then
        kinds[id], roles[id], planes[id] = "plane", role_of(record), unit
        if base then more.fly_round(unit) end
        return
    end
    if more.nukes and hard() then
        local name = more.name(record)
        if more.fusions[name] then more.fusion[id] = unit end
        if more.long_guns[name] then more.berthas[id] = unit end
        if more.beam_guns[name] then more.beams[id] = unit end
        if more.launchers[name] then
            kinds[id] = "silo"
            if not more.silo then more.silo = { unit = unit, after = 0 } end
            return
        end
    end
    if more.siege and hard() and more.heavy[more.name(record)] then
        more.batteries[id] = { unit = unit }
    end
    if is_mex(record) then
        kinds[id], counts.mex = "mex", counts.mex + 1
        local x, z = at(unit)
        local spot = spot_at(x, z)
        if spot ~= nil then spot.held, spot.asked = id, 0 end
        mines[id] = unit
        if DEBUG then print(string.format("mine at %.0f,%.0f metal %d", x, z, metal_under(math.floor(x / 16), math.floor(z / 16)))) end
    elseif is_plant(record) or is_air_plant(record) then
        if is_air_plant(record) then
            kinds[id], air_plants[id] = "air plant", unit
        else
            kinds[id], counts.plant = "plant", counts.plant + 1
        end
        plants[id] = unit
        -- Swap the nearest ordered yard for the real one.
        local x, z = at(unit)
        local nearest, nearest_d
        for index = 1, #yards do
            local yard = yards[index]
            if yard.built ~= true then
                local d = distance2(x, z, yard.x, yard.z)
                if nearest_d == nil or d < nearest_d then nearest, nearest_d = index, d end
            end
        end
        if nearest ~= nil and nearest_d < 200 * 200 then table.remove(yards, nearest) end
        yards[#yards + 1] = { x = x, z = z, tick = me.tick, built = true, id = id }
    elseif is_maker(record) then
        kinds[id] = "maker"
        add_maker(unit)
    elseif store_kind(record) ~= nil then
        kinds[id] = "store"
        stores = stores + 1
    elseif is_defence(record) then
        kinds[id], counts.defence = "defence", counts.defence + 1
        local x, z = at(unit)
        guns[id] = { x = x, z = z, kind = gun_kind(record), cost = field(record, "buildcostmetal") }
        for builder_id, order in pairs(gun_orders) do
            if distance2(x, z, order.x, order.z) < 48 * 48 then gun_orders[builder_id] = nil end
        end
    elseif is_radar(record) then
        kinds[id], radars = "radar", radars + 1
    elseif energy_output(record) > 0 then
        if is_geo(record) then
            local x, z = at(unit)
            for index = 1, #vents do
                if distance2(vents[index].x, vents[index].z, x, z) < 100 * 100 then vents[index].held = id end
            end
        end
        kinds[id], counts.energy = "energy", counts.energy + 1
    elseif (is_constructor(record) or (hard() and record.canfly == true and record.builder == true)) then
        kinds[id] = "builder"
        builders[id] = unit
        -- Clear the factory floor first, or nothing else can be built there.
        if rally ~= nil and base ~= nil then
            local x, z = at(unit)
            local dx, dz = rally.x - x, rally.z - z
            local far = math.max(math.sqrt(dx * dx + dz * dz), 1)
            unit:move({ x = math.floor(x + dx / far * 220), z = math.floor(z + dz / far * 220) })
            busy_until[id] = me.tick + 5 * SECOND
        end
        more.step_out(unit, maker)
    elseif is_combat(record) then
        if DEBUG and more.name(record) == "CORKROG" then print("krogoth ready") end
        kinds[id], roles[id] = "combat", role_of(record)
        if record.canfly ~= true and count_of(guards) < guards_wanted()
            and (count_of(guards) < 2 or brain.random(3) == 1) then
            guards[id] = unit
        else
            reserve[id] = unit
        end
        if guards[id] ~= nil then patrol(unit)
        else more.muster(unit) end
        more.step_out(unit, maker)
    elseif not air_war and record.canfly == true and record.canattack == true and role_of(record) ~= nil then
        kinds[id], roles[id] = "plane", role_of(record)
        planes[id] = unit
        if rally ~= nil then unit:move({ x = math.floor(base.x), z = math.floor(base.z) }) end
    end
end

function hooks.onUnitDestroyed(unit, _, wreck)
    if wreck ~= nil and hard() and #wrecks >= 80 then table.remove(wrecks, 1) end
    if wreck ~= nil and #wrecks < 80 then
        -- The unit is gone and has no record any more; its wreck is named after it.
        local name = string.match(tostring(wreck.name), "^(.-)_") or ""
        local record = units[string.upper(name)]
        local metal = record ~= nil and field(record, "buildcostmetal") or 0
        if metal >= 60 then
            wrecks[#wrecks + 1] = { x = num(wreck.x), z = num(wreck.z), metal = metal, retry = 0, till = me.tick + 300 * SECOND }
        end
    end
    local id = unit.id
    more.fusion[id] = nil
    if more.silo and more.silo.unit.id == id then more.silo, more.silo_after = nil, 0 end
    local kind = kinds[id]
    if kind == nil then return end
    kinds[id] = nil
    more.wing[id], more.batteries[id], more.light[id] = nil, nil, nil
    if more.sortie then more.sortie.roster[id] = nil end
    more.hurt[id], more.pads[id] = nil, nil
    if kind == "air engineer" then
        more.engineer, more.engineer_after, more.assisting = nil, 0, false
        return
    end
    if kind == "mex" then
        counts.mex, mines[id] = math.max(0, counts.mex - 1), nil
        for index = 1, #spots do
            if spots[index].held == id then
                spots[index].held, spots[index].retry = nil, me.tick + (spots[index].kept_for ~= nil and 40 or 120) * SECOND
            end
        end
    elseif kind == "plant" then
        counts.plant, plants[id], stalled[id] = math.max(0, counts.plant - 1), nil, nil
        for index = #yards, 1, -1 do
            if yards[index].id == id then table.remove(yards, index) end
        end
    elseif kind == "air plant" then
        air_plants[id], plants[id] = nil, nil
        for index = #yards, 1, -1 do
            if yards[index].id == id then table.remove(yards, index) end
        end
    elseif kind == "maker" then
        drop_maker(id)
    elseif kind == "store" then
        stores = stores - 1
    elseif kind == "defence" then
        counts.defence = math.max(0, counts.defence - 1)
        if guns[id] ~= nil then
            -- A cheap one is put up again at once.
            if hard() and guns[id].cost <= 300 then
                gun_metal = gun_metal + guns[id].cost
                for index = 1, #front do front[index].shut = 0 end
            end
            lost_guns[(#lost_guns < 24) and #lost_guns + 1 or brain.random(24)] = { x = guns[id].x, z = guns[id].z, till = me.tick + 240 * SECOND }
        end
        guns[id] = nil
    elseif kind == "radar" then
        radars = radars - 1
    elseif kind == "energy" then
        for index = 1, #vents do
            if vents[index].held == id then vents[index].held, vents[index].retry = nil, me.tick + 120 * SECOND end
        end
        counts.energy = math.max(0, counts.energy - 1)
    elseif kind == "builder" then
        counts.builder, builders[id] = math.max(0, counts.builder - 1), nil
    else
        reserve[id], army[id], sent_after[id] = nil, nil, nil
        guards[id], planes[id], roles[id] = nil, nil, nil
    end
end

-- The waiting units answer an attack on anything that is not fighting.
function hooks.onUnitDamaged(unit, attacker, _, kind)
    if kind ~= "weapon" or attacker == nil or attacker.alive ~= true then return end
    if commander ~= nil and unit.id == commander.id then
        com.hit = me.tick
        pick_up_orders()
    end
    local part = kinds[unit.id]
    if part == "combat" and army[unit.id] ~= nil then
        -- A soldier busy with something harmless turns on whoever shoots at it.
        local entry = sent_after[unit.id]
        if entry ~= nil and me.tick - (entry.turned or 0) > 4 * SECOND and attacker.type ~= nil
            and (attacker.type.canfly ~= true or roles[unit.id] == "sky") and attacker.type.canattack == true
            and (not alive(entry.target) or entry.target.type.canattack ~= true)
            and (out_of_reach[attacker.id] or 0) <= me.tick then
            local x, z = at(unit)
            local ax, az = at(attacker)
            if distance2(x, z, ax, az) > CLOSE * CLOSE then return end
            unit:attack(attacker)
            sent_after[unit.id] = { target = attacker, id = attacker.id, x = x, z = z, tick = me.tick, turned = me.tick, health = num(attacker.health_percent) }
        end
        return
    end
    if part == "combat" or part == "plane" then return end
    -- A builder shot at away from home drops what it is doing and comes back.
    if part == "builder" and builders[unit.id] ~= nil and rally ~= nil then
        local x, z = at(unit)
        if more.is_medic(unit.id) then
            if me.tick >= more.medic.flee and #front > 0 then
                unit:move({ x = math.floor(front[1].x + (base.x - front[1].x) * 0.3), z = math.floor(front[1].z + (base.z - front[1].z) * 0.3) })
                more.medic.flee, more.medic.wreck, more.medic.walks = me.tick + 6 * SECOND, nil, nil
            end
        elseif not more.ours(x, z, 0.7) then
            unit:move(rally)
            busy_until[unit.id] = me.tick + 8 * SECOND
        end
    end
    if me.tick - last_alarm < 3 * SECOND then return end
    last_alarm = me.tick
    -- Guns go up where it hurts.
    if #hits < 40 then
        local x, z = at(unit)
        hits[#hits + 1] = { x = x, z = z, till = me.tick + 180 * SECOND }
        gun_metal = gun_metal + (hard() and 15 or 8)
    end
    local flier = attacker.type ~= nil and attacker.type.canfly == true
    local ax, az = at(attacker)
    for _, group in ipairs({ guards, reserve }) do
        for id, guard in pairs(group) do
            -- The guards do not follow a raider across the map.
            if alive(guard) and (not flier or roles[id] == "sky")
                and (group == reserve or distance2(ax, az, base.x, base.z) < 1600 * 1600) then guard:attack(attacker) end
        end
    end
end

-- A mine that could not be built is tried again later, not over and over.
function hooks.onCommandDone(unit, what, result)
    -- A cell with no tree on it: nothing is wrong with the builder.
    if result == "failed" and what == "Reclaim" then
        if more.is_medic(unit.id) then more.medic.result = result end
        return
    end
    if more.is_medic(unit.id) then more.medic.result = result end
    if result ~= "failed" or (kinds[unit.id] ~= "builder" and unit ~= commander) then return end
    no_help[unit.id] = me.tick + 60 * SECOND
    for index = 1, #spots do
        local spot = spots[index]
        if spot.by == unit.id and spot.held == nil then
            local x, z = at(unit)
            if hard() and distance2(x, z, spot.x, spot.z) > 300 * 300 then
                -- It never got there. That may be the builder's trouble, not the
                -- deposit's: the others may still try, and it does other work.
                spot.by, spot.retry, spot.missed = nil, me.tick + 5 * SECOND, (spot.missed or 0) + 1
                if spot.missed >= 3 then spot.retry, spot.missed = me.tick + 180 * SECOND, 0 end
                more.no_metal[unit.id] = me.tick + 60 * SECOND
            else spot.by, spot.retry = nil, me.tick + 180 * SECOND end
            if DEBUG then print(string.format("MEXFAIL %.0f,%.0f by %s at %.0f,%.0f", spot.x, spot.z, tostring(unit.type_name), num(unit.x), num(unit.z))) end
        end
    end
end

function hooks.onUnitIdle(unit)
    if army[unit.id] ~= nil and alive(unit) and ready then send(unit) end
end

function hooks.fits() return true end

function hooks.start(_, _, saved)
    if type(saved) == "table" and type(saved.waves) == "number" then waves = saved.waves end
    if type(saved) == "table" and saved.rich == true then rich_start = true end
    if not armed then
        armed = true
        brain.every(STEP, step)
    end
end

function hooks.save()
    return { waves = waves, rich = rich_start }
end

return hooks
