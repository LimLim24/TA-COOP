-- SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
-- SPDX-License-Identifier: GPL-3.0-only

-- Warlord: a computer player that expands onto metal at once, keeps every
-- factory building, and sends its army in waves that grow. Where the enemy
-- cannot be walked to it builds aircraft and hovercraft instead.
--
-- It reads unit records by what they do (extracts metal, makes energy,
-- builds, fights), never by name, so it plays any side and any mod that
-- keeps those fields. It sees every unit, as the built-in player does.

local hooks = {}

-- Game ticks in one second, and how often the plan is looked at again.
local SECOND = 30
local STEP = 15
local DEBUG = false

local armed = false
local ready = false
local base, enemy_base, rally
local commander
local spots = {}

-- This seat's living units by id, each with the part it plays.
local builders, plants, army, reserve = {}, {}, {}, {}
local counts = { mex = 0, energy = 0, plant = 0, defence = 0, builder = 0 }
local kinds = {}        -- unit id -> the part counted for it
local busy_until = {}   -- builder id -> the tick it may be asked again
local waves, last_wave = 0, 0
local last_alarm = 0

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

local function structure(record)
    return record.bmcode == 0
end

local function is_mex(record)
    return structure(record) and field(record, "extractsmetal") > 0
end

-- How much energy a building of this record makes on this map.
local function energy_output(record)
    if not structure(record) or field(record, "makesmetal") > 0 then return 0 end
    if field(record, "extractsmetal") > 0 then return 0 end
    local made = field(record, "energymake") - field(record, "energyuse")
    local wind = field(record, "windgenerator")
    if wind > 0 then
        local low, high = num(game.map.wind_min), num(game.map.wind_max)
        -- A windmill makes its full figure only in a wind of 5000; in less
        -- it makes that share. The middle of the map's range is the guess.
        made = math.max(made, wind * math.min(1, (low + high) / 2 / 5000))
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

local function is_defence(record)
    return structure(record) and record.canattack == true and record.builder ~= true
        and land(record) and field(record, "buildcostmetal") > 0
end

-- What a factory of this record builds, read once.
local plant_menus = {}
local function plant_menu(record)
    local key = record.unitname
    local menu = plant_menus[key]
    if menu ~= nil then return menu end
    menu = { combat = {}, constructors = {} }
    local list = game.build_list(record)
    if type(list) == "table" then
        for index = 1, #list do
            local built = list[index]
            if is_combat(built) then menu.combat[#menu.combat + 1] = built
            elseif is_constructor(built) then menu.constructors[#menu.constructors + 1] = built end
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

-- A unit with nothing to do. A new unit left waiting on the factory floor
-- ("Park") counts, and so does a builder that was only lending a hand.
local helping = {}

local function free(unit)
    local kind, _, idle = unit:head_order()
    if kind == nil or idle == true or kind == "Park" then return true end
    if helping[unit.id] == true then return true end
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
                        asked = ok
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
    -- Metal deposits, one for each patch.
    local cells = game.map:metal_spots()
    if type(cells) == "table" then
        for index = 1, #cells do
            -- A deposit's cell is its top-left corner; the metal is the 3 by 3 block from there.
            local x, z = cells[index].cx * 16 + 24, cells[index].cz * 16 + 24
            -- A deposit is a patch of several cells: gather them and aim for
            -- the middle, where an extractor covers the most metal.
            local joined = false
            for other = 1, #spots do
                local spot = spots[other]
                if distance2(spot.x, spot.z, x, z) < 64 * 64 then
                    spot.sx, spot.sz, spot.n = spot.sx + x, spot.sz + z, spot.n + 1
                    spot.x, spot.z = spot.sx / spot.n, spot.sz / spot.n
                    joined = true
                    break
                end
            end
            if not joined and #spots < 400 then
                spots[#spots + 1] = { x = x, z = z, sx = x, sz = z, n = 1, held = nil, retry = 0 }
            end
        end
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
    menu = { mex = nil, energy = {}, plants = {}, defences = {} }
    local list = game.build_list(record)
    if type(list) == "table" then
        for index = 1, #list do
            local built = list[index]
            if land(built) and structure(built) then
                if is_mex(built) then
                    if menu.mex == nil or field(built, "extractsmetal") > field(menu.mex, "extractsmetal") then
                        menu.mex = built
                    end
                elseif is_plant(built) then menu.plants[#menu.plants + 1] = built
                elseif is_defence(built) then menu.defences[#menu.defences + 1] = built
                elseif energy_output(built) > 0 then menu.energy[#menu.energy + 1] = built end
            end
        end
    end
    menus[key] = menu
    return menu
end

local function metal_income() return num(me.metal_produced) end
local function energy_income() return num(me.energy_produced) end

local function energy_short()
    local stored, room = num(me.energy), math.max(num(me.energy_storage), 1)
    if stored < room * 0.3 then return true end
    -- A full store means there is enough, whatever the wind is doing.
    if stored > room * 0.85 then return false end
    return energy_income() < 25 + 18 * metal_income() + 30 * counts.plant
end

local function metal_floating()
    return num(me.metal) > math.max(num(me.metal_storage), 1) * 0.55
end

-- Ground kept open around each factory, built or ordered, so new units can
-- drive out. A factory walled in by its own base builds nothing.
local yards = {}

local function near_yard(x, z, gap)
    for index = 1, #yards do
        local yard = yards[index]
        if distance2(x, z, yard.x, yard.z) < gap * gap then return true end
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

local function place(builder, record, x, z, radius, gap, anywhere)
    gap = gap or 190
    for try = 1, 10 do
        local tx, tz = x, z
        if try > 1 then
            tx = x + (brain.random(2 * radius + 1) - radius - 1)
            tz = z + (brain.random(2 * radius + 1) - radius - 1)
        end
        local facing = brain.random(4) - 1
        local reach = try == 1 and radius or math.max(60, math.floor(radius / 3))
        local _, _, px, pz = brain.place(record, { x = math.floor(tx), z = math.floor(tz) }, reach, facing)
        if px ~= nil and not near_yard(num(px), num(pz), gap) and (anywhere or not on_street(num(px), num(pz))) then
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
    local rich = metal_income() >= 10
    for index = 1, #menu.energy do
        local record = menu.energy[index]
        local cost = math.max(field(record, "buildcostmetal"), 1)
        local made = energy_output(record)
        if cost <= purse and made > 0 then
            list[#list + 1] = { record = record, score = rich and made or made / cost }
        end
    end
    table.sort(list, function(a, b) return a.score > b.score end)
    return list
end

-- Whether a builder of this record can get from the base to a metal patch.
local function spot_open(spot, record)
    if record == nil or record.canfly == true then return true end
    if spot.open == nil then spot.open = {} end
    local key = record.unitname
    local known = spot.open[key]
    if known == nil then
        local ok, result = pcall(function()
            return game.map:reachable(base_point, { x = math.floor(spot.x), z = math.floor(spot.z) }, record)
        end)
        known = (not ok) or result ~= false
        spot.open[key] = known
    end
    return known
end

local function nearest_spot(x, z, reach, record)
    local best, best_distance
    local tick = me.tick
    local asked = 0
    for index = 1, #spots do
        local spot = spots[index]
        if spot.held == nil and spot.retry <= tick then
            if air_war and (spot.open == nil or spot.open[record and record.unitname or ""] == nil) then
                asked = asked + 1
                if asked > 12 then goto continue end
            end
            if air_war and not spot_open(spot, record) then goto continue end
            local d = distance2(x, z, spot.x, spot.z)
            if d <= reach * reach and (best_distance == nil or d < best_distance) then
                best, best_distance = spot, d
            end
        end
        ::continue::
    end
    return best
end

local function metal_map()
    return #spots == 0 or num(game.map.surface_metal) >= 100
end

local function try_mex(builder, menu, reach)
    if menu.mex == nil then return false end
    local x, z = at(builder)
    if metal_map() then
        if counts.mex >= 6 + counts.plant * 6 then return false end
        return place(builder, menu.mex, x, z, 240)
    end
    local spot
    if builder == commander and counts.plant > 0 then
        -- The commander stays close to home once the base is going.
        spot = nearest_spot(base.x, base.z, reach, builder.type)
    else
        spot = nearest_spot(x, z, reach, builder.type)
    end
    if spot == nil then return false end
    if place(builder, menu.mex, spot.x, spot.z, 8, 100, true) or place(builder, menu.mex, spot.x, spot.z, 40, 100, true) then
        spot.retry = me.tick + 60 * SECOND
        return true
    end
    spot.retry = me.tick + 90 * SECOND
    return false
end

local function try_energy(builder, menu)
    local list = energy_choices(menu)
    if #list == 0 then return false end
    -- Power goes behind the base, away from the enemy and the factories;
    -- beside the base when there is no room behind it.
    local far = math.max(math.sqrt(distance2(base.x, base.z, rally.x, rally.z)), 1)
    local bx = base.x - (rally.x - base.x) / far * 200
    local bz = base.z - (rally.z - base.z) / far * 200
    for index = 1, math.min(#list, 3) do
        local record = list[index].record
        if place(builder, record, bx, bz, 420) then return true end
        if place(builder, record, base.x, base.z, 700) then return true end
    end
    return false
end

local function plants_wanted()
    local most = hard() and 8 or (easy() and 2 or 4)
    return math.min(most, 1 + math.floor(metal_income() / 5))
end

local function try_plant(builder, menu)
    if #menu.plants == 0 then return false end
    if counts.plant + plant_orders_now() >= plants_wanted() and not (metal_floating() and counts.plant + plant_orders_now() < 10 and hard()) then
        return false
    end
    -- A kind of factory not owned yet comes first; the dearest of those is the
    -- one whose units are strongest.
    local best, best_score
    for index = 1, #menu.plants do
        local record = menu.plants[index]
        local owned = me:unit_count_of(record) or 0
        local cost = field(record, "buildcostmetal")
        if cost <= num(me.metal) + metal_income() * 120 then
            local score = (owned == 0 and 100000 or 0) + (counts.plant == 0 and -cost or cost) - owned * 2000
            if best_score == nil or score > best_score then best, best_score = record, score end
        end
    end
    if best == nil then return false end
    -- Factories go on the enemy's side of the base, well apart.
    local far = math.max(math.sqrt(distance2(base.x, base.z, rally.x, rally.z)), 1)
    local fx = base.x + (rally.x - base.x) / far * 240
    local fz = base.z + (rally.z - base.z) / far * 240
    local ok, px, pz = place(builder, best, fx, fz, 420, 330)
    if ok then
        if DEBUG then print(string.format("plant order %s by %s at %.0f,%.0f metal %.0f", tostring(best.unitname), tostring(builder.type_name), px, pz, num(me.metal))) end
        yards[#yards + 1] = { x = px, z = pz, tick = me.tick }
        return true
    end
    return false
end

local function try_defence(builder, menu)
    if #menu.defences == 0 then return false end
    local wanted = math.min(hard() and 10 or 5, math.floor(counts.mex / 3))
    if counts.defence >= wanted then return false end
    if counts.defence >= 2 and not metal_floating() then return false end
    local purse = num(me.metal)
    local best
    for index = 1, #menu.defences do
        local record = menu.defences[index]
        local cost = field(record, "buildcostmetal")
        if cost <= purse and (best == nil or cost > field(best, "buildcostmetal")) then best = record end
    end
    if best == nil then return false end
    -- The first guns stand by the base, on the side the enemy comes from.
    if counts.defence < 4 then
        local far = math.max(math.sqrt(distance2(base.x, base.z, rally.x, rally.z)), 1)
        local gx = base.x + (rally.x - base.x) / far * 260
        local gz = base.z + (rally.z - base.z) / far * 260
        return place(builder, best, gx, gz, 260)
    end
    return place(builder, best, rally.x, rally.z, 400)
end

local function help_a_plant(builder)
    local x, z = at(builder)
    local best, best_distance
    for _, plant in pairs(plants) do
        if alive(plant) then
            local px, pz = at(plant)
            local d = distance2(x, z, px, pz)
            if best_distance == nil or d < best_distance then best, best_distance = plant, d end
        end
    end
    if best ~= nil then return builder:guard(best) == true end
    return false
end

-- Gives a free builder its next job. The order of the tries is the plan.
local function task(builder, is_commander)
    local id = builder.id
    if (busy_until[id] or 0) > me.tick then return end
    if not free(builder) then return end
    local menu = builder_menu(builder.type)
    helping[id] = nil
    local reach = is_commander and (counts.plant == 0 and 1500 or 700) or 100000
    busy_until[id] = me.tick + 2 * SECOND
    if counts.mex < 3 and try_mex(builder, menu, reach) then return end
    if counts.energy < 2 and try_energy(builder, menu) then return end
    if counts.plant + plant_orders_now() == 0 and try_plant(builder, menu) then return end
    if energy_short() and try_energy(builder, menu) then return end
    -- Metal piling up is metal wasted: more factories before more mines.
    if metal_floating() and try_plant(builder, menu) then return end
    if try_mex(builder, menu, reach) then return end
    if try_plant(builder, menu) then return end
    if try_defence(builder, menu) then return end
    if metal_floating() and try_energy(builder, menu) then return end
    if help_a_plant(builder) then
        helping[id] = true
        busy_until[id] = me.tick + 20 * SECOND
    end
end

local function constructors_wanted()
    if easy() then return 2 end
    return math.min(hard() and 10 or 6, 2 + counts.plant + math.floor(metal_income() / 6))
end

-- Chooses what a free factory builds next.
local function produce(plant)
    if not free(plant) then return end
    local menu = plant_menu(plant.type)
    if #menu.constructors > 0 and counts.builder < constructors_wanted() then
        local fighting = count_of(reserve) + count_of(army)
        local first = hard() and 3 or 2
        if counts.builder < first or fighting >= 3 * (counts.builder - first + 1) then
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
    local low = math.max(1, allowed - 3)
    plant:queue(list[low + brain.random(allowed - low + 1) - 1])
end

local function target_for(unit)
    return me:nearest_enemy(unit.x, unit.z)
end

local function send(unit)
    local target = target_for(unit)
    if target ~= nil then
        unit:attack(target)
    else
        unit:move(enemy_base)
    end
end

local function launch_wave()
    for id, unit in pairs(reserve) do
        if alive(unit) then
            army[id] = unit
            send(unit)
        end
    end
    reserve = {}
    waves, last_wave = waves + 1, me.tick
end

local function review_army()
    local waiting = count_of(reserve)
    local late = me.tick - last_wave > (hard() and 150 or 240) * SECOND
    if waiting >= wave_size() or (waiting >= 5 and late and waves > 0) then launch_wave() end
    local asked = 0
    for id, unit in pairs(army) do
        if not alive(unit) then
            army[id] = nil
        elseif asked < 40 and free(unit) then
            send(unit)
            asked = asked + 1
        end
    end
end

local fleeing_until = 0

local function go_home()
    commander:move({ x = math.floor(base.x), z = math.floor(base.z) })
    fleeing_until = me.tick + 12 * SECOND
    busy_until[commander.id] = fleeing_until
end

-- Losing the commander can lose the game, so it shoots what comes close,
-- backs away from the other commander (whose blast would take it too), and
-- walks home when hurt or when it has strayed.
local function mind_commander()
    if not alive(commander) or base == nil then return end
    local x, z = at(commander)
    local away2 = distance2(x, z, base.x, base.z)
    local enemy = me:nearest_enemy(commander.x, commander.z)
    if enemy ~= nil and enemy.alive == true then
        local ex, ez = at(enemy)
        local d2 = distance2(x, z, ex, ez)
        local other_commander = enemy.type ~= nil and enemy.type.commander == true
        if other_commander then
            if d2 <= 520 * 520 and me.tick >= fleeing_until then
                for _, guard in pairs(reserve) do
                    if alive(guard) then guard:attack(enemy) end
                end
                if away2 > 200 * 200 then
                    go_home()
                else
                    -- Already home: step directly away from it.
                    local far = math.max(math.sqrt(d2), 1)
                    commander:move({ x = math.floor(x + (x - ex) / far * 400), z = math.floor(z + (z - ez) / far * 400) })
                    fleeing_until = me.tick + 8 * SECOND
                    busy_until[commander.id] = fleeing_until
                end
            end
            return
        end
        if d2 <= 230 * 230 and num(me.energy) >= 500 then
            commander:dgun(enemy)
            return
        end
    end
    if me.tick < fleeing_until then return end
    local health = num(commander.health_percent)
    if health > 0 and health <= 1 then health = health * 100 end
    if health > 0 and health < 55 and away2 > 250 * 250 then
        go_home()
    elseif counts.plant > 0 and away2 > 1100 * 1100 then
        go_home()
    end
end

local function step()
    if not prepare() then return end
    if alive(commander) then task(commander, true) end
    for id, builder in pairs(builders) do
        if alive(builder) then task(builder, false) else builders[id] = nil end
    end
    for id, plant in pairs(plants) do
        if alive(plant) then produce(plant) else plants[id] = nil end
    end
    drop_stale_yards()
    review_army()
    mind_commander()
    if DEBUG and me.tick % (300 * SECOND) < STEP then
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
        print(string.format("mex %d energy %d plants %d(+%d) builders %d(%d) defence %d | metal %.0f/%.0f +%.1f | energy %.0f/%.0f +%.0f | reserve %d army %d waves %d",
            counts.mex, counts.energy, counts.plant, plant_orders_now(), counts.builder, count_of(builders), counts.defence,
            num(me.metal), num(me.metal_storage), metal_income(), num(me.energy), num(me.energy_storage), energy_income(),
            count_of(reserve), count_of(army), waves))
    end
end

local function spot_at(x, z)
    for index = 1, #spots do
        if distance2(spots[index].x, spots[index].z, x, z) < 56 * 56 then return spots[index] end
    end
    return nil
end

function hooks.onUnitFinished(unit)
    local record = unit.type
    if record == nil or unit.alive ~= true or kinds[unit.id] ~= nil then return end
    if record.commander == true then
        commander = unit
        return
    end
    local id = unit.id
    if is_mex(record) then
        kinds[id], counts.mex = "mex", counts.mex + 1
        local x, z = at(unit)
        local spot = spot_at(x, z)
        if spot ~= nil then spot.held = id end
    elseif is_plant(record) then
        kinds[id], counts.plant = "plant", counts.plant + 1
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
    elseif is_defence(record) then
        kinds[id], counts.defence = "defence", counts.defence + 1
    elseif energy_output(record) > 0 then
        kinds[id], counts.energy = "energy", counts.energy + 1
    elseif is_constructor(record) then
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
    elseif is_combat(record) then
        kinds[id] = "combat"
        reserve[id] = unit
        if rally ~= nil then unit:move(rally) end
    end
end

function hooks.onUnitDestroyed(unit)
    local id = unit.id
    local kind = kinds[id]
    if kind == nil then return end
    kinds[id] = nil
    if kind == "mex" then
        counts.mex = math.max(0, counts.mex - 1)
        for index = 1, #spots do
            if spots[index].held == id then
                spots[index].held, spots[index].retry = nil, me.tick + 120 * SECOND
            end
        end
    elseif kind == "plant" then
        counts.plant, plants[id] = math.max(0, counts.plant - 1), nil
        for index = #yards, 1, -1 do
            if yards[index].id == id then table.remove(yards, index) end
        end
    elseif kind == "defence" then
        counts.defence = math.max(0, counts.defence - 1)
    elseif kind == "energy" then
        counts.energy = math.max(0, counts.energy - 1)
    elseif kind == "builder" then
        counts.builder, builders[id] = math.max(0, counts.builder - 1), nil
    else
        reserve[id], army[id] = nil, nil
    end
end

-- The waiting units answer an attack on anything that is not fighting.
function hooks.onUnitDamaged(unit, attacker, _, kind)
    if kind ~= "weapon" or attacker == nil or attacker.alive ~= true then return end
    if me.tick - last_alarm < 3 * SECOND then return end
    local part = kinds[unit.id]
    if part == "combat" then return end
    last_alarm = me.tick
    for _, guard in pairs(reserve) do
        if alive(guard) then guard:attack(attacker) end
    end
end

function hooks.onUnitIdle(unit)
    if army[unit.id] ~= nil and alive(unit) and ready then send(unit) end
end

function hooks.fits() return true end

function hooks.start(_, _, saved)
    if type(saved) == "table" and type(saved.waves) == "number" then waves = saved.waves end
    if not armed then
        armed = true
        brain.every(STEP, step)
    end
end

function hooks.save()
    return { waves = waves }
end

return hooks
