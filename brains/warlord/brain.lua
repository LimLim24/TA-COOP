-- SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
-- SPDX-License-Identifier: GPL-3.0-only

-- Warlord 2.0: a competitive, mod-agnostic Total Annihilation AI.
--
-- Key capabilities:
--   * Exact 3x3 metal-deposit placement + Geothermal power + active wreck reclaim
--   * Real stall detection (energy_spent vs energy_requested) + KAIK metal-maker hysteresis
--   * Deliberate T1 -> T2 tech transition (caps T1 labs, rushes T2 lab & T2 constructors,
--     upgrades T1 Mexes -> Moho Mexes, scales into Fusion + Moho Makers + T2 heavy army)
--   * Early Radar Towers so long-range units and artillery fire at full range
--   * 16x16 Ground + Air Threat Map guiding safe expansion, safe reclaim, flanking raids,
--     and low-AA bomber/gunship strikes
--   * Combined-arms production (raiders, assault, skirmishers, artillery, mobile AA,
--     fighters, bombers/gunships) adapting dynamically to enemy air & static defenses
--   * Early fast raiding packs targeting undefended enemy Mexes & Constructors
--   * Strategic late-game weapons: Anti-Nuke interceptors (stockpiled), Long-Range Plasma
--     Cannons (LRPC), and Nuke Silos
--   * Active Commander micro (D-Gun, anti-commander kiting, factory assist, home repair)

local hooks = {}

local SECOND = 30
local STEP = 15
local DEBUG = false

local armed = false
local ready = false
local base, enemy_base, rally
local commander
local spots = {}
local geo_spots = {}

-- Living units by id, grouped by role.
local builders, plants, army, reserve, raiders = {}, {}, {}, {}, {}
local air_fighters, air_strikers = {}, {}
local silos, antinukes = {}, {}
local counts = {
    mex = 0, moho_mex = 0, energy = 0, plant = 0, t1_plant = 0, t2_plant = 0,
    air_plant = 0, defence = 0, builder = 0, t2_builder = 0, radar = 0,
    antinuke = 0, nuke = 0, lrpc = 0,
}
local kinds = {}        -- unit id -> role tag
local busy_until = {}   -- builder id -> tick it may be tasked again
local helping = {}      -- builder id -> true while assisting a build/factory
local waves, last_wave = 0, 0
local last_alarm = 0

-- Standing guns, enemy intel counters, and recent enemy attack locations.
local guns = {}
local hits = {}
local enemy_aircraft = 0
local enemy_defences = 0
local enemy_has_nuke = false

-- Reclaimable wrecks recorded from onUnitDestroyed.
local wrecks = {}

-- ---------------------------------------------------------------------------
-- Safe numeric / record helpers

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
    local n = 0
    for _, unit in pairs(list) do
        if alive(unit) then n = n + 1 end
    end
    return n
end

local function hard() return me.difficulty == "hard" end
local function easy() return me.difficulty == "easy" end

local function land(record)
    return field(record, "minwaterdepth") <= 0
end

local function structure(record)
    return record.bmcode == 0
end

local function weapon_of(record, slot)
    if record == nil then return nil end
    local name = record[slot or "weapon1"]
    if type(name) == "string" and name ~= "" then return weapons[name] end
    return nil
end

local function max_weapon_range(record)
    local best = 0
    for _, key in ipairs({ "weapon1", "weapon2", "weapon3" }) do
        local w = weapon_of(record, key)
        if w ~= nil and w.waterweapon ~= true then
            local r = field(w, "range")
            if r > best then best = r end
        end
    end
    return best
end

-- ---------------------------------------------------------------------------
-- Unit & building classification (mod-agnostic, cached)

local function is_mex(record)
    return structure(record) and field(record, "extractsmetal") > 0
end

-- Distinguishes Moho / T2 extractors from T1 extractors by extraction rate or cost.
local base_mex_rate = 0
local function is_moho_mex(record)
    if not is_mex(record) then return false end
    if base_mex_rate > 0 and field(record, "extractsmetal") >= base_mex_rate * 2.5 then return true end
    return field(record, "buildcostmetal") >= 400
end

local function is_maker(record)
    return structure(record) and field(record, "makesmetal") > 0 and field(record, "energyuse") > 0
end

local function is_geo_plant(record)
    if not structure(record) or field(record, "extractsmetal") > 0 or field(record, "makesmetal") > 0 then
        return false
    end
    local uname = type(record.unitname) == "string" and string.upper(record.unitname) or ""
    if string.find(uname, "GEO", 1, true) ~= nil and field(record, "energymake") >= 100 then
        return true
    end
    return false
end

local function store_kind(record)
    if not structure(record) or record.builder == true or record.canattack == true then return nil end
    if field(record, "metalstorage") >= 500 then return "metal_store" end
    if field(record, "energystorage") >= 1000 then return "energy_store" end
    return nil
end

local function is_radar(record)
    if not structure(record) or record.builder == true or record.canattack == true then return false end
    if is_mex(record) or is_maker(record) or store_kind(record) ~= nil then return false end
    return field(record, "radardistance") >= 800 and land(record)
end

local function energy_output(record)
    if not structure(record) or field(record, "makesmetal") > 0 or field(record, "extractsmetal") > 0 then
        return 0
    end
    local made = field(record, "energymake") - field(record, "energyuse")
    local wind = field(record, "windgenerator")
    if wind > 0 then
        local low, high = num(game.map.wind_min), num(game.map.wind_max)
        made = math.max(made, wind * math.min(1, (low + high) / 2 / 5000))
    end
    return made
end

local function is_antinuke(record)
    if not structure(record) or not land(record) then return false end
    local w = weapon_of(record, "weapon1")
    return w ~= nil and w.interceptor == true
end

local function is_nuke(record)
    if not structure(record) or not land(record) then return false end
    local w = weapon_of(record, "weapon1")
    return w ~= nil and w.stockpile == true and w.interceptor ~= true and field(record, "buildcostmetal") >= 900
end

local function is_lrpc(record)
    if not structure(record) or not land(record) or record.canattack ~= true then return false end
    local w = weapon_of(record, "weapon1")
    return w ~= nil and w.stockpile ~= true and w.interceptor ~= true and field(w, "range") >= 1800
end

local air_war = false
local base_point, enemy_point
local reach_cache = {}
local commander_plants = {} -- unitname -> true if buildable by commander (i.e. T1 factory)

local function can_reach(record)
    if record.canfly == true then return true end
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
    return record.canmove == true and record.builder == true and record.commander ~= true and land(record)
end

local function is_t2_constructor(record)
    if not is_constructor(record) then return false end
    local list = game.build_list(record)
    if type(list) == "table" then
        for i = 1, #list do
            if is_moho_mex(list[i]) or energy_output(list[i]) >= 500 then return true end
        end
    end
    return false
end

local gun_kinds = {}
local function gun_kind(record)
    local key = record.unitname
    local known = gun_kinds[key]
    if known == nil then
        known = false
        local w = weapon_of(record, "weapon1")
        if w ~= nil and w.stockpile ~= true and w.interceptor ~= true
            and w.waterweapon ~= true and field(w, "range") > 0 and field(w, "range") < 1800 then
            local missile = w.guidance == true and w.tracks == true and field(w, "range") >= 500
            known = (w.toairweapon == true or missile) and "air" or "ground"
        end
        gun_kinds[key] = known
    end
    return known or nil
end

local function is_defence(record)
    return structure(record) and record.canattack == true and record.builder ~= true
        and land(record) and field(record, "buildcostmetal") > 0 and gun_kind(record) ~= nil
end

-- Classifies combat units into tactical roles:
-- "fighter", "bomber", "aa", "artillery", "raider", "skirmisher", "assault"
local combat_roles = {}
local function combat_role(record)
    local key = record.unitname
    local cached = combat_roles[key]
    if cached ~= nil then return cached end
    local w = weapon_of(record, "weapon1")
    local range = max_weapon_range(record)
    local speed = field(record, "maxvelocity")
    local cost = field(record, "buildcostmetal")
    local hp = field(record, "maxdamage")
    local to_air = w ~= nil and (w.toairweapon == true or (w.guidance == true and w.tracks == true and range >= 450))
    local role
    if record.canfly == true then
        role = to_air and "fighter" or "bomber"
    elseif to_air and (w.toairweapon == true or hp < 900) then
        role = "aa"
    elseif range >= 480 then
        role = "artillery"
    elseif speed >= 1.9 and cost <= 240 then
        role = "raider"
    elseif range >= 320 and hp < 1200 then
        role = "skirmisher"
    else
        role = "assault"
    end
    combat_roles[key] = role
    return role
end

local plant_menus = {}
local function plant_menu(record)
    local key = record.unitname
    local menu = plant_menus[key]
    if menu ~= nil then return menu end
    menu = {
        combat = {}, constructors = {},
        raiders = {}, assault = {}, skirmishers = {}, artillery = {}, aa = {},
        fighters = {}, bombers = {},
        is_air = false, is_t2 = false,
    }
    local list = game.build_list(record)
    local air_count, ground_count = 0, 0
    if type(list) == "table" then
        for i = 1, #list do
            local built = list[i]
            if is_combat(built) then
                menu.combat[#menu.combat + 1] = built
                if built.canfly == true then air_count = air_count + 1 else ground_count = ground_count + 1 end
                local r = combat_role(built)
                if r == "raider" then menu.raiders[#menu.raiders + 1] = built
                elseif r == "skirmisher" then menu.skirmishers[#menu.skirmishers + 1] = built
                elseif r == "artillery" then menu.artillery[#menu.artillery + 1] = built
                elseif r == "aa" then menu.aa[#menu.aa + 1] = built
                elseif r == "fighter" then menu.fighters[#menu.fighters + 1] = built
                elseif r == "bomber" then menu.bombers[#menu.bombers + 1] = built
                else menu.assault[#menu.assault + 1] = built end
            elseif is_constructor(built) then
                menu.constructors[#menu.constructors + 1] = built
                if is_t2_constructor(built) then menu.is_t2 = true end
            end
        end
    end
    local by_cost = function(a, b) return field(a, "buildcostmetal") < field(b, "buildcostmetal") end
    table.sort(menu.combat, by_cost)
    table.sort(menu.raiders, by_cost)
    table.sort(menu.assault, by_cost)
    table.sort(menu.skirmishers, by_cost)
    table.sort(menu.artillery, by_cost)
    table.sort(menu.aa, by_cost)
    table.sort(menu.fighters, by_cost)
    table.sort(menu.bombers, by_cost)
    menu.is_air = air_count > 0 and ground_count == 0
    if not commander_plants[key] and field(record, "buildcostmetal") >= 1000 then
        menu.is_t2 = true
    end
    plant_menus[key] = menu
    return menu
end

local function is_plant(record)
    if not (structure(record) and record.builder == true and land(record)) then return false end
    return #plant_menu(record).combat > 0
end

-- ---------------------------------------------------------------------------
-- Unit idle & order state helpers

local function free(unit)
    local kind, _, idle = unit:head_order()
    if kind == nil or idle == true or kind == "Park" then return true end
    if helping[unit.id] == true then return true end
    return kind == "Move_Ground" and kinds[unit.id] == "builder"
end

-- ---------------------------------------------------------------------------
-- 16x16 Dynamic Threat Map (KAIK / BARbarian inspired)

local GRID_N = 16
local ground_threat = {}
local air_threat = {}
local world_w, world_h = 4096, 4096

local function threat_cell(x, z)
    local gx = math.max(1, math.min(GRID_N, math.floor(x * GRID_N / world_w) + 1))
    local gz = math.max(1, math.min(GRID_N, math.floor(z * GRID_N / world_h) + 1))
    return (gz - 1) * GRID_N + gx, gx, gz
end

local function clear_threat()
    for i = 1, GRID_N * GRID_N do
        ground_threat[i] = 0
        air_threat[i] = 0
    end
end

local function add_threat(grid, x, z, amount, spread)
    local _, gx, gz = threat_cell(x, z)
    for dz = -1, 1 do
        local nz = gz + dz
        if nz >= 1 and nz <= GRID_N then
            for dx = -1, 1 do
                local nx = gx + dx
                if nx >= 1 and nx <= GRID_N then
                    local idx = (nz - 1) * GRID_N + nx
                    local w = (dx == 0 and dz == 0) and 1.0 or (spread or 0.35)
                    grid[idx] = (grid[idx] or 0) + amount * w
                end
            end
        end
    end
end

local function ground_threat_at(x, z)
    local idx = threat_cell(x, z)
    return ground_threat[idx] or 0
end

local function air_threat_at(x, z)
    local idx = threat_cell(x, z)
    return air_threat[idx] or 0
end

-- ---------------------------------------------------------------------------
-- Map scanning: metal deposits, geo spots, enemy start

local function find_commander()
    local found
    me:each_unit(function(unit)
        if found == nil and unit.type ~= nil and unit.type.commander == true then found = unit end
    end)
    return found
end

local function metal_under(cx, cz)
    local map, sum = game.map, 0
    for dz = -1, 1 do
        for dx = -1, 1 do sum = sum + num(map:metal(cx + dx, cz + dz)) end
    end
    return sum
end

local function find_spots()
    local cells = game.map:metal_spots()
    if type(cells) ~= "table" then return end
    local found = {}
    for index = 1, math.min(#cells, 600) do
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
                x = new.cx * 16 + 8, z = new.cz * 16 + 8,
                held = nil, moho = false, retry = 0,
            }
        end
    end
end

local function find_geo_spots()
    local ok, cells = pcall(function() return game.map:geo_spots() end)
    if not ok or type(cells) ~= "table" then return end
    for i = 1, math.min(#cells, 64) do
        local x, z = cells[i].cx * 16 + 24, cells[i].cz * 16 + 24
        local dup = false
        for j = 1, #geo_spots do
            if distance2(geo_spots[j].x, geo_spots[j].z, x, z) < 96 * 96 then dup = true break end
        end
        if not dup then
            geo_spots[#geo_spots + 1] = { x = x, z = z, held = nil, retry = 0 }
        end
    end
end

local function prepare()
    if ready then return true end
    commander = find_commander()
    if commander == nil then return false end
    local list = game.build_list(commander.type)
    if type(list) ~= "table" or #list == 0 then return false end
    world_w = math.max(num(game.map.world_width), 512)
    world_h = math.max(num(game.map.world_height), 512)
    clear_threat()
    -- Record commander's T1 mex rate and T1 factory names before classifying.
    for i = 1, #list do
        local rec = list[i]
        if is_mex(rec) then
            local rate = field(rec, "extractsmetal")
            if base_mex_rate == 0 or rate < base_mex_rate then base_mex_rate = rate end
        elseif structure(rec) and rec.builder == true and land(rec) then
            commander_plants[rec.unitname] = true
        end
    end
    local bx, bz = at(commander)
    base = { x = bx, z = bz }
    local ex, ez = world_w - bx, world_h - bz
    local rows = me:players()
    local nearest
    for i = 1, #rows do
        local row = rows[i]
        if row.player ~= me.player and row.allied ~= true and row.start_x ~= nil then
            local x, z = num(row.start_x), num(row.start_z)
            local d = distance2(bx, bz, x, z)
            if nearest == nil or d < nearest then nearest, ex, ez = d, x, z end
        end
    end
    enemy_base = { x = math.floor(ex), z = math.floor(ez) }
    base_point = { x = math.floor(bx), z = math.floor(bz) }
    enemy_point = enemy_base
    -- Check if ground units can walk to enemy base.
    for i = 1, #list do
        local rec = list[i]
        if rec.bmcode == 0 and rec.builder == true then
            local made = game.build_list(rec)
            local asked = false
            if type(made) == "table" then
                for j = 1, #made do
                    local u = made[j]
                    if u.canmove == true and u.canattack == true and u.canfly ~= true
                        and u.builder ~= true and land(u) and field(u, "maxwaterdepth") < 200 then
                        local ok, res = pcall(function() return game.map:reachable(base_point, enemy_point, u) end)
                        if ok and res == false then air_war = true end
                        asked = ok
                        break
                    end
                end
            end
            if asked then break end
        end
    end
    local length = math.sqrt(distance2(bx, bz, ex, ez))
    local step_f = length > 1 and math.min(360, length / 3) / length or 0
    rally = { x = math.floor(bx + (ex - bx) * step_f), z = math.floor(bz + (ez - bz) * step_f) }
    find_spots()
    find_geo_spots()
    if DEBUG then
        print(string.format("Warlord 2.0 ready: spots=%d geos=%d air_war=%s", #spots, #geo_spots, tostring(air_war)))
    end
    ready = true
    return true
end

-- ---------------------------------------------------------------------------
-- Builder menus (cached per constructor type)

local menus = {}
local function builder_menu(record)
    local key = record.unitname
    local menu = menus[key]
    if menu ~= nil then return menu end
    menu = {
        mex = nil, energy = {}, geo = nil, plants = {}, t1_plants = {}, t2_plants = {},
        air_plants = {}, defences = {}, makers = {}, radar = nil,
        antinuke = nil, nuke = nil, lrpc = nil,
        metal_store = nil, energy_store = nil,
    }
    local list = game.build_list(record)
    if type(list) == "table" then
        for i = 1, #list do
            local built = list[i]
            if land(built) and structure(built) then
                if is_mex(built) then
                    if menu.mex == nil or field(built, "extractsmetal") > field(menu.mex, "extractsmetal") then
                        menu.mex = built
                    end
                elseif is_geo_plant(built) then
                    if menu.geo == nil or energy_output(built) > energy_output(menu.geo) then
                        menu.geo = built
                    end
                elseif is_maker(built) then
                    menu.makers[#menu.makers + 1] = built
                elseif store_kind(built) ~= nil then
                    local sk = store_kind(built)
                    if menu[sk] == nil then menu[sk] = built end
                elseif is_radar(built) then
                    if menu.radar == nil or field(built, "radardistance") > field(menu.radar, "radardistance") then
                        menu.radar = built
                    end
                elseif is_antinuke(built) then
                    menu.antinuke = built
                elseif is_nuke(built) then
                    menu.nuke = built
                elseif is_lrpc(built) then
                    if menu.lrpc == nil or field(built, "buildcostmetal") < field(menu.lrpc, "buildcostmetal") then
                        menu.lrpc = built
                    end
                elseif is_plant(built) then
                    menu.plants[#menu.plants + 1] = built
                    local pm = plant_menu(built)
                    if pm.is_air then
                        menu.air_plants[#menu.air_plants + 1] = built
                    elseif pm.is_t2 then
                        menu.t2_plants[#menu.t2_plants + 1] = built
                    else
                        menu.t1_plants[#menu.t1_plants + 1] = built
                    end
                elseif is_defence(built) then
                    menu.defences[#menu.defences + 1] = built
                elseif energy_output(built) > 0 then
                    menu.energy[#menu.energy + 1] = built
                end
            end
        end
    end
    menus[key] = menu
    return menu
end

-- ---------------------------------------------------------------------------
-- Economy & real stall detection

local function metal_income() return num(me.metal_produced) end
local function energy_income() return num(me.energy_produced) end

local function energy_stalling()
    local stored, room = num(me.energy), math.max(num(me.energy_storage), 1)
    if stored < room * 0.2 then return true end
    local req, spent = num(me.energy_requested), num(me.energy_spent)
    if req > 30 and spent > 0 and spent < req * 0.85 and stored < room * 0.5 then return true end
    return false
end

local function energy_short()
    local stored, room = num(me.energy), math.max(num(me.energy_storage), 1)
    if energy_stalling() then return true end
    if stored < room * 0.35 then return true end
    if stored > room * 0.85 then return false end
    return energy_income() < 30 + 20 * metal_income() + 35 * counts.plant + 80 * counts.t2_plant
end

local function metal_floating()
    return num(me.metal) > math.min(math.max(num(me.metal_storage), 1) * 0.50, 1100)
end

-- Metal converters (KAIK hysteresis: off <60% & falling, all off <25%, on >90%).
local makers = {}
local makers_on = 0
local stores = 0
local maker_wait = 0
local last_energy
local overflow = 0
local maker_order_after, store_order_after = 0, 0

local function add_maker(unit)
    local rec = unit.type
    local use = math.max(field(rec, "energyuse"), 1)
    local entry = { unit = unit, id = unit.id, use = use, rate = field(rec, "makesmetal") / use }
    local slot = #makers + 1
    for i = 1, #makers do
        if entry.rate > makers[i].rate then slot = i break end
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
    for i = 1, #makers do
        if makers[i].id == id then
            table.remove(makers, i)
            if i <= makers_on then makers_on = makers_on - 1 end
            return
        end
    end
end

local function mind_makers()
    local stored, room = num(me.energy), math.max(num(me.energy_storage), 1)
    local waste = 0
    if stored >= room * 0.96 then
        waste = math.max(0, num(me.energy_produced) - num(me.energy_spent))
    end
    overflow = overflow * 0.94 + waste * 0.06
    local change = (stored - (last_energy or stored)) * SECOND / STEP
    last_energy = stored
    if me.tick < maker_wait then return end
    if stored < room * 0.25 or energy_stalling() then
        for i = 1, makers_on do makers[i].unit:on(false) end
        makers_on = 0
        maker_wait = me.tick + 2 * SECOND
    elseif stored < room * 0.60 and change < 0 then
        while makers_on > 0 and change < 0 do
            local entry = makers[makers_on]
            entry.unit:on(false)
            change = change + entry.use
            makers_on = makers_on - 1
        end
        maker_wait = me.tick + 2 * SECOND
    elseif stored > room * 0.88 and makers_on < #makers then
        makers_on = makers_on + 1
        makers[makers_on].unit:on(true)
        maker_wait = me.tick + SECOND
    end
end

-- ---------------------------------------------------------------------------
-- Base layout, factory doorways, anti-jam, and site placement

local yards = {}
local bad_sites = {}

local function near_yard(x, z, gap)
    for i = 1, #yards do
        local y = yards[i]
        if distance2(x, z, y.x, y.z) < gap * gap then return true end
        if math.abs(x - y.x) < 88 and z > y.z and z < y.z + 260 then return true end
    end
    return false
end

local function drop_stale_yards()
    for i = #yards, 1, -1 do
        local y = yards[i]
        if y.built ~= true and me.tick - y.tick >= 150 * SECOND then table.remove(yards, i) end
    end
end

local function plant_orders_now()
    local n = 0
    for i = 1, #yards do
        local y = yards[i]
        if y.built ~= true and me.tick - y.tick < 150 * SECOND then n = n + 1 end
    end
    return n
end

local function on_street(x, z)
    return x % 288 < 96 or z % 288 < 96
end

local function on_free_spot(x, z)
    for i = 1, #spots do
        local spot = spots[i]
        if spot.held == nil and distance2(x, z, spot.x, spot.z) < 64 * 64 then return true end
    end
    return false
end

local function is_bad_site(x, z)
    for i = #bad_sites, 1, -1 do
        local site = bad_sites[i]
        if me.tick > site.till then
            table.remove(bad_sites, i)
        elseif distance2(x, z, site.x, site.z) < 80 * 80 then
            return true
        end
    end
    return false
end

local function door_open(record, x, z, tight, probe)
    local menu = plant_menu(record)
    local unit = menu.constructors[1] or menu.combat[#menu.combat]
    if unit == nil or unit.canfly == true then return true end
    local ok, result = pcall(function()
        local cx, cz = math.floor(x / 16), math.floor(z / 16)
        local side = tight and 1 or 2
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
        return game.map:reachable(door, base_point, unit) ~= false
            or game.map:reachable(door, enemy_point, unit) ~= false
    end)
    return (not ok) or result
end

local function place(builder, record, x, z, radius, gap, anywhere)
    gap = gap or 190
    local plant = is_plant(record)
    local probe
    if plant then
        local bm = builder_menu(builder.type)
        probe = bm.energy[1] or bm.mex
    end
    for try = 1, plant and 36 or 12 do
        local tx, tz = x, z
        if try > 1 then
            local spread = plant and try > 10 and try <= 20 and radius * 2 or radius
            spread = math.max(60, math.floor(spread * math.min(1, try / 8)))
            if plant and try > 20 then spread = radius * 3 end
            tx = x + (brain.random(2 * spread + 1) - spread - 1)
            tz = z + (brain.random(2 * spread + 1) - spread - 1)
        end
        local desperate = plant and try > 30 and (counts.plant < 2 or metal_floating())
        local facing = plant and not desperate and 0 or brain.random(4) - 1
        local reach = try == 1 and radius or math.max(60, math.floor(radius / 3))
        local _, _, px, pz = brain.place(record, { x = math.floor(tx), z = math.floor(tz) }, reach, facing)
        local room = plant and try > 10 and 215 or gap
        if px ~= nil and not near_yard(num(px), num(pz), room)
            and not on_free_spot(num(px), num(pz))
            and (anywhere or (plant and try > 10) or not on_street(num(px), num(pz)))
            and not is_bad_site(num(px), num(pz))
            and (not plant or desperate or door_open(record, num(px), num(pz), try > 14, probe)) then
            if builder:build(record, { x = px, z = pz }, facing) == true then
                return true, num(px), num(pz)
            end
            return false
        end
    end
    return false
end

local function place_behind(builder, record)
    local x, z = at(builder)
    if distance2(x, z, base.x, base.z) < 600 * 600 and place(builder, record, x, z, 200) then return true end
    local far = math.max(math.sqrt(distance2(base.x, base.z, rally.x, rally.z)), 1)
    local bx = base.x - (rally.x - base.x) / far * 220
    local bz = base.z - (rally.z - base.z) / far * 220
    return place(builder, record, bx, bz, 440) or place(builder, record, base.x, base.z, 720)
end

-- ---------------------------------------------------------------------------
-- Economy builders: Mex, Moho upgrade, Geo, Energy, Radar, Makers, Storage

local function metal_map()
    return #spots == 0 or num(game.map.surface_metal) >= 100
end

local function spot_open(spot, builder)
    local rec = builder.type
    if rec == nil or rec.canfly == true or not air_war then return true end
    if spot.shut == nil then spot.shut, spot.open = {}, {} end
    local key = rec.unitname
    if spot.open[key] then return true end
    if (spot.shut[key] or 0) > me.tick then return false end
    local ok, result = pcall(function()
        local from = { x = math.floor(num(builder.x)), z = math.floor(num(builder.z)) }
        local answered = false
        for dz = -80, 80, 80 do
            for dx = -80, 80, 80 do
                local side = { x = math.floor(spot.x + dx), z = math.floor(spot.z + dz) }
                local meets = game.map:reachable(from, side, rec)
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

local function nearest_spot(x, z, reach, builder, careful)
    for _ = 1, 8 do
        local best, best_score
        local tick = me.tick
        for i = 1, #spots do
            local spot = spots[i]
            if spot.held == nil and spot.retry <= tick
                and not (spot.shut ~= nil and (spot.shut[builder.type.unitname] or 0) > tick)
                and not (careful and distance2(spot.x, spot.z, base.x, base.z) * 2.2
                    > distance2(spot.x, spot.z, enemy_base.x, enemy_base.z)) then
                local d2 = distance2(x, z, spot.x, spot.z)
                local threat = ground_threat_at(spot.x, spot.z)
                if d2 <= reach * reach and threat < (careful and 25 or 180) then
                    -- Prefer closer, richer, safer deposits.
                    local score = math.sqrt(d2) + threat * 6 - spot.metal * 2
                    if best_score == nil or score < best_score then best, best_score = spot, score end
                end
            end
        end
        if best == nil or spot_open(best, builder) then return best end
    end
    return nil
end

local function place_on_spot(builder, mex, spot)
    local best_cx, best_cz, best_metal
    for dz = -1, 1 do
        for dx = -1, 1 do
            local cx, cz = spot.cx + dx, spot.cz + dz
            local m = metal_under(cx, cz)
            if m >= spot.metal * 0.7 and (best_metal == nil or m > best_metal) then
                local ok, clear = pcall(function() return brain.site(mex, cx, cz, 0) end)
                if ok and clear == true then best_cx, best_cz, best_metal = cx, cz, m end
            end
        end
    end
    if best_cx == nil then return false end
    return builder:build(mex, { x = best_cx * 16 + 8, z = best_cz * 16 + 8 }, 0) == true
end

local function try_mex(builder, menu, reach)
    if menu.mex == nil then return false end
    local x, z = at(builder)
    if metal_map() then
        local cap = is_moho_mex(menu.mex) and (8 + counts.t2_plant * 8) or (6 + counts.plant * 6)
        if counts.mex >= cap then return false end
        return (place(builder, menu.mex, (x + base.x) / 2, (z + base.z) / 2, 380, 150, true))
    end
    local spot
    if builder == commander and counts.plant > 0 then
        spot = nearest_spot(base.x, base.z, reach, builder, true)
    else
        spot = nearest_spot(x, z, reach, builder, builder == commander)
    end
    if spot == nil then return false end
    if place_on_spot(builder, menu.mex, spot) then
        spot.retry = me.tick + 60 * SECOND
        spot.by = builder.id
        return true
    end
    spot.retry = me.tick + 90 * SECOND
    return false
end

-- T2 Constructors reclaim old T1 Mexes on our richest safe deposits to upgrade them to Moho!
local mex_units = {} -- unit id -> unit handle
local function try_moho_upgrade(builder, menu)
    if menu.mex == nil or not is_moho_mex(menu.mex) or metal_map() then return false end
    if energy_income() < 350 or num(me.metal) < 250 then return false end
    local bx, bz = at(builder)
    local best_spot, best_unit, best_score
    for i = 1, #spots do
        local spot = spots[i]
        if spot.held ~= nil and not spot.moho and spot.retry <= me.tick then
            local old = mex_units[spot.held]
            if alive(old) and ground_threat_at(spot.x, spot.z) < 60 then
                local d = math.sqrt(distance2(bx, bz, spot.x, spot.z))
                local score = spot.metal * 10 - d * 0.25
                if best_score == nil or score > best_score then
                    best_spot, best_unit, best_score = spot, old, score
                end
            end
        end
    end
    if best_unit == nil then return false end
    -- Reclaim the old T1 Mex; once destroyed, onUnitDestroyed frees the spot and this
    -- T2 builder immediately builds the Moho Mex on top of it!
    if builder:reclaim(best_unit) == true then
        best_spot.retry = me.tick + 30 * SECOND
        busy_until[builder.id] = me.tick + 6 * SECOND
        return true
    end
    return false
end

local function try_geo(builder, menu, reach)
    if menu.geo == nil or #geo_spots == 0 then return false end
    local cost = field(menu.geo, "buildcostmetal")
    if cost > num(me.metal) + metal_income() * 40 then return false end
    local bx, bz = at(builder)
    local best, best_d
    for i = 1, #geo_spots do
        local g = geo_spots[i]
        if g.held == nil and g.retry <= me.tick and ground_threat_at(g.x, g.z) < 80 then
            local d2 = distance2(bx, bz, g.x, g.z)
            if d2 <= reach * reach and (best_d == nil or d2 < best_d) then
                best, best_d = g, d2
            end
        end
    end
    if best == nil then return false end
    local _, _, px, pz = brain.place(menu.geo, { x = math.floor(best.x), z = math.floor(best.z) }, 24, 0)
    if px ~= nil and builder:build(menu.geo, { x = px, z = pz }, 0) == true then
        best.retry = me.tick + 90 * SECOND
        return true
    end
    best.retry = me.tick + 120 * SECOND
    return false
end

local function energy_choices(menu)
    local list = {}
    local purse = num(me.metal) + metal_income() * 90
    local rich = metal_income() >= 10
    local power = num(me.energy) + energy_income() * 45
    for i = 1, #menu.energy do
        local rec = menu.energy[i]
        local cost = math.max(field(rec, "buildcostmetal"), 1)
        local made = energy_output(rec)
        if cost <= purse and made > 0 and field(rec, "buildcostenergy") <= power then
            list[#list + 1] = { record = rec, score = rich and made or (made / cost) }
        end
    end
    table.sort(list, function(a, b) return a.score > b.score end)
    return list
end

local function try_energy(builder, menu)
    -- Grab a safe nearby Geothermal vent first if affordable!
    if counts.plant > 0 and try_geo(builder, menu, builder == commander and 900 or 2600) then
        return true
    end
    local list = energy_choices(menu)
    for i = 1, math.min(#list, 3) do
        if place_behind(builder, list[i].record) then return true end
    end
    return false
end

local function try_radar(builder, menu)
    if menu.radar == nil or counts.plant == 0 then return false end
    local wanted = counts.t2_plant > 0 and 2 or 1
    if counts.radar >= wanted then return false end
    if num(me.energy) < num(me.energy_storage) * 0.35 then return false end
    local far = math.max(math.sqrt(distance2(base.x, base.z, rally.x, rally.z)), 1)
    local rx = base.x + (rally.x - base.x) / far * (counts.radar == 0 and 180 or 420)
    local rz = base.z + (rally.z - base.z) / far * (counts.radar == 0 and 180 or 420)
    return (place(builder, menu.radar, rx, rz, 280, 140, true))
end

local function try_maker(builder, menu)
    if #menu.makers == 0 or me.tick < maker_order_after or makers_on < #makers then return false end
    if metal_floating() then return false end
    local best, best_rate
    for i = 1, #menu.makers do
        local rec = menu.makers[i]
        local use = field(rec, "energyuse")
        if use <= overflow * 1.15 and field(rec, "buildcostmetal") <= num(me.metal) + metal_income() * 15 then
            local rate = field(rec, "makesmetal") / use
            if best_rate == nil or rate > best_rate then best, best_rate = rec, rate end
        end
    end
    if best == nil or not place_behind(builder, best) then return false end
    maker_order_after = me.tick + 10 * SECOND
    overflow = math.max(0, overflow - field(best, "energyuse"))
    return true
end

-- Active battlefield wreck reclamation!
local function try_reclaim(builder, reach)
    if builder.type == nil or builder.type.canreclamate ~= true then return false end
    if metal_floating() or #wrecks == 0 then return false end
    local bx, bz = at(builder)
    local best_idx, best_d
    for i = #wrecks, 1, -1 do
        local w = wrecks[i]
        if me.tick > w.till then
            table.remove(wrecks, i)
        elseif w.retry <= me.tick and ground_threat_at(w.x, w.z) < 40 then
            local d2 = distance2(bx, bz, w.x, w.z)
            if d2 <= reach * reach and (best_d == nil or d2 < best_d) then
                best_idx, best_d = i, d2
            end
        end
    end
    if best_idx == nil then return false end
    local w = wrecks[best_idx]
    if builder:reclaim({ x = math.floor(w.x), z = math.floor(w.z) }) == true then
        w.retry = me.tick + 45 * SECOND
        busy_until[builder.id] = me.tick + 8 * SECOND
        return true
    end
    table.remove(wrecks, best_idx)
    return false
end

-- Repair damaged Commander, factories, or heavy defenses near home.
local function try_repair(builder, reach)
    local bx, bz = at(builder)
    local best, best_score
    local function check(u, priority)
        if not alive(u) or u.id == builder.id then return end
        local hp = num(u.health_percent)
        if hp > 0 and hp <= 1 then hp = hp * 100 end
        if hp <= 0 or hp >= 82 then return end
        local ux, uz = at(u)
        local d2 = distance2(bx, bz, ux, uz)
        if d2 <= reach * reach and ground_threat_at(ux, uz) < 80 then
            local score = priority + (100 - hp) - math.sqrt(d2) * 0.05
            if best_score == nil or score > best_score then best, best_score = u, score end
        end
    end
    if alive(commander) then check(commander, 120) end
    for _, plant in pairs(plants) do check(plant, 80) end
    if best ~= nil and builder:repair(best) == true then
        busy_until[builder.id] = me.tick + 8 * SECOND
        return true
    end
    return false
end

-- ---------------------------------------------------------------------------
-- Factories & T1 -> T2 Tech Transition

local stalled = {}
local no_guard = {}
local function working_plants()
    local n = 0
    for id in pairs(plants) do
        if (stalled[id] or 0) < 100 then n = n + 1 end
    end
    return n
end

local function plants_wanted()
    local most = hard() and 6 or (easy() and 2 or 4)
    return math.min(most, 1 + math.floor(metal_income() / 9))
end

local function t2_ready()
    if easy() then return metal_income() >= 18 and energy_income() >= 260 end
    return counts.t1_plant >= 1 and metal_income() >= 10 and energy_income() >= 200
end

local function try_store(builder, menu)
    if me.tick < store_order_after or counts.plant < 2 then return false end
    local rec
    local e_room, m_room = num(me.energy_storage), num(me.metal_storage)
    if menu.energy_store ~= nil and num(me.energy) > e_room * 0.85
        and e_room < energy_income() * 6 and num(me.metal) > m_room * 0.35 then
        rec = menu.energy_store
    elseif menu.metal_store ~= nil and num(me.metal) > m_room * 0.85
        and m_room < metal_income() * 50 and working_plants() >= plants_wanted() then
        rec = menu.metal_store
    end
    if rec == nil or field(rec, "buildcostmetal") > num(me.metal) then return false end
    if not place_behind(builder, rec) then return false end
    store_order_after = me.tick + 120 * SECOND
    return true
end

local function mind_plants()
    if me.tick % (5 * SECOND) >= STEP then return end
    local plenty = num(me.metal) > num(me.metal_storage) * 0.4 and num(me.energy) > num(me.energy_storage) * 0.25
    for id, plant in pairs(plants) do
        if alive(plant) and plenty then
            stalled[id] = (stalled[id] or 0) + 5
            if stalled[id] % 40 == 0 then
                no_guard[id] = me.tick + 40 * SECOND
                local px, pz = at(plant)
                local side = stalled[id] % 80 == 0 and 260 or -260
                me:each_unit(function(unit)
                    if unit.finished ~= false and unit.type ~= nil and unit.type.canmove == true
                        and not structure(unit.type) then
                        local x, z = at(unit)
                        if math.abs(x - px) < 100 and z > pz - 90 and z < pz + 220 then
                            unit:move({ x = math.floor(px + side), z = math.floor(pz + 300) })
                            busy_until[unit.id] = me.tick + 8 * SECOND
                            helping[unit.id] = nil
                        end
                    end
                end)
            end
        end
    end
end

local function try_plant(builder, menu, want_t2_only)
    if #menu.plants == 0 then return false end
    if plant_orders_now() >= 1 + math.floor(counts.builder / 6) then return false end
    local want_t2 = t2_ready() and #menu.t2_plants > 0 and counts.t2_plant < (hard() and 3 or 1)
    if want_t2_only and not want_t2 then return false end

    local pool = menu.plants
    if want_t2 then
        pool = menu.t2_plants
    elseif air_war and #menu.air_plants > 0 and counts.air_plant == 0 then
        pool = menu.air_plants
    elseif not air_war and counts.plant >= 2 and counts.air_plant == 0 and #menu.air_plants > 0
        and hard() and (enemy_aircraft > 0 or metal_income() >= 16) then
        pool = menu.air_plants
    elseif #menu.t1_plants > 0 and counts.t1_plant < (hard() and 2 or 2) then
        pool = menu.t1_plants
    end

    if not want_t2 and working_plants() + plant_orders_now() >= plants_wanted()
        and not (metal_floating() and working_plants() + plant_orders_now() < 8 and hard()) then
        return false
    end

    local best, best_score
    for i = 1, #pool do
        local rec = pool[i]
        local owned = me:unit_count_of(rec) or 0
        local cost = field(rec, "buildcostmetal")
        if cost <= num(me.metal) + metal_income() * (want_t2 and 160 or 100) then
            local score = (owned == 0 and 100000 or 0) + (counts.plant == 0 and -cost or cost) - owned * 3000
            if best_score == nil or score > best_score then best, best_score = rec, score end
        end
    end
    if best == nil then return false end

    local far = math.max(math.sqrt(distance2(base.x, base.z, rally.x, rally.z)), 1)
    local fx = base.x + (rally.x - base.x) / far * 240
    local fz = base.z + (rally.z - base.z) / far * 240
    local ok, px, pz = place(builder, best, fx, fz, 440, 320)
    if ok then
        yards[#yards + 1] = { x = px, z = pz, tick = me.tick, by = builder.id }
        return true
    end
    return false
end

-- ---------------------------------------------------------------------------
-- Defenses & Strategic Weapons (Anti-Nuke, LRPC, Nuke)

local gun_metal = 120
local gun_orders = {}

local function mind_guns()
    local share = hard() and 0.08 or (easy() and 0.05 or 0.07)
    if counts.plant > 0 then
        gun_metal = math.min(gun_metal + metal_income() * share * STEP / SECOND, 320 + metal_income() * 60)
    end
    for i = #hits, 1, -1 do
        if hits[i].till < me.tick then table.remove(hits, i) end
    end
    for id, order in pairs(gun_orders) do
        if order.till < me.tick then
            gun_metal = gun_metal + order.cost
            bad_sites[#bad_sites + 1] = { x = order.x, z = order.z, till = me.tick + 240 * SECOND }
            gun_orders[id] = nil
        end
    end
    for id, order in pairs(gun_orders) do
        local b = builders[id] or (commander ~= nil and commander.id == id and commander or nil)
        if not alive(b) then order.till = 0
        elseif me.tick - order.tick > 10 * SECOND and free(b) then order.till = math.min(order.till, me.tick) end
    end
    -- Stockpile Anti-Nukes and Nukes!
    if me.tick % (15 * SECOND) < STEP then
        for id, u in pairs(antinukes) do
            if alive(u) then u:stockpile(3) else antinukes[id] = nil end
        end
        for id, u in pairs(silos) do
            if alive(u) then u:stockpile(1) else silos[id] = nil end
        end
    end
end

local function guns_near(x, z, reach, kind)
    local n = 0
    for _, g in pairs(guns) do
        if g.kind == kind and distance2(x, z, g.x, g.z) < reach * reach then n = n + 1 end
    end
    for _, g in pairs(gun_orders) do
        if g.kind == kind and distance2(x, z, g.x, g.z) < reach * reach then n = n + 1 end
    end
    return n
end

local function guns_of(kind)
    local n = 0
    for _, g in pairs(guns) do if g.kind == kind then n = n + 1 end end
    for _, g in pairs(gun_orders) do if g.kind == kind then n = n + 1 end end
    return n
end

local function choose_gun(menu, kind)
    local ceiling = math.max(300, metal_income() * 48)
    local best, cheapest
    for i = 1, #menu.defences do
        local rec = menu.defences[i]
        if gun_kind(rec) == kind then
            local cost = field(rec, "buildcostmetal")
            if cheapest == nil or cost < field(cheapest, "buildcostmetal") then cheapest = rec end
            if cost <= ceiling and (best == nil or cost > field(best, "buildcostmetal")) then best = rec end
        end
    end
    return best or cheapest
end

local function gun_post(builder, kind, reach)
    local bx, bz = at(builder)
    local whole = math.max(distance2(base.x, base.z, enemy_base.x, enemy_base.z), 1)
    local best, best_score
    local function consider(x, z, worth)
        if distance2(bx, bz, x, z) > reach * reach then return end
        local score = worth - 3 * guns_near(x, z, 380, kind)
        for i = 1, #hits do
            if distance2(x, z, hits[i].x, hits[i].z) < 500 * 500 then score = score + 2.5 break end
        end
        score = score - 2 * math.min(1.5, math.sqrt(distance2(x, z, enemy_base.x, enemy_base.z) / whole))
        score = score - math.sqrt(distance2(bx, bz, x, z)) / 1500
        if best_score == nil or score > best_score then best, best_score = { x = x, z = z }, score end
    end
    consider(base.x, base.z, 5)
    for _, plant in pairs(plants) do
        if alive(plant) then
            local x, z = at(plant)
            consider(x, z, 4.2)
        end
    end
    if kind == "ground" then
        for i = 1, #spots do
            if spots[i].held ~= nil then consider(spots[i].x, spots[i].z, spots[i].moho and 4.5 or 3.5) end
        end
    end
    return best
end

local function try_defence(builder, menu, reach)
    if #menu.defences == 0 or counts.plant == 0 then return false end
    local ground, air = guns_of("ground"), guns_of("air")
    local most = math.min(hard() and 36 or (easy() and 8 or 18), 3 + counts.plant + math.floor(counts.mex / 2) + math.floor(#hits / 4))
    if ground + air >= most then return false end
    local kind = "ground"
    if air < math.floor(ground / 4) or (enemy_aircraft > 0 and air < math.min(3 + math.floor(enemy_aircraft / 2), ground + 2)) then
        kind = "air"
    end
    local rec = choose_gun(menu, kind)
    if rec == nil then
        kind = kind == "air" and "ground" or "air"
        rec = choose_gun(menu, kind)
    end
    if rec == nil then return false end
    local cost = field(rec, "buildcostmetal")
    local idle = metal_floating() and num(me.metal) > cost and working_plants() >= plants_wanted()
    if gun_metal < cost and not idle then return false end
    local post = gun_post(builder, kind, reach)
    if post == nil then return false end
    local far = math.max(math.sqrt(distance2(post.x, post.z, enemy_base.x, enemy_base.z)), 1)
    local ahead = kind == "ground" and math.min(150, far / 3) or 0
    local gx = post.x + (enemy_base.x - post.x) / far * ahead
    local gz = post.z + (enemy_base.z - post.z) / far * ahead
    local ok, px, pz = place(builder, rec, gx, gz, 170, 110, true)
    if not ok then return false end
    gun_metal = math.max(0, gun_metal - cost)
    gun_orders[builder.id] = { x = px, z = pz, kind = kind, cost = cost, tick = me.tick, till = me.tick + 120 * SECOND }
    return true
end

local function try_strategic(builder, menu)
    if easy() or counts.t2_plant == 0 then return false end
    -- Counter enemy nuke silos immediately with an Anti-Nuke!
    if enemy_has_nuke and menu.antinuke ~= nil and counts.antinuke == 0
        and num(me.metal) + metal_income() * 60 >= field(menu.antinuke, "buildcostmetal") then
        if place_behind(builder, menu.antinuke) then return true end
    end
    -- Late-game Long-Range Plasma Cannon (Big Bertha / Intimidator) when eco is booming!
    if menu.lrpc ~= nil and counts.lrpc < (hard() and 2 or 1)
        and metal_income() >= 45 and energy_income() >= 1500
        and num(me.metal) > 1200 then
        if place_behind(builder, menu.lrpc) then return true end
    end
    return false
end

-- ---------------------------------------------------------------------------
-- Builder assist, rising builds, unsticking, and master builder task queue

local rising = {}
local rising_at = -1000

local function look_at_rising()
    if me.tick - rising_at < 2 * SECOND then return end
    rising_at = me.tick
    rising = {}
    me:each_unit(function(unit)
        if unit.finished == false and unit.type ~= nil and structure(unit.type) then
            rising[#rising + 1] = unit
        end
    end)
end

local no_help = {}
local function help_a_build(builder, reach)
    if (no_help[builder.id] or 0) > me.tick then return false end
    local x, z = at(builder)
    local best, best_score
    for i = 1, #rising do
        local u = rising[i]
        if alive(u) and u.finished == false and (is_plant(u.type) or is_lrpc(u.type) or energy_output(u.type) >= 500) then
            local ux, uz = at(u)
            local d2 = distance2(x, z, ux, uz)
            if d2 <= reach * reach then
                local prio = (is_plant(u.type) and plant_menu(u.type).is_t2) and 1000 or 0
                local score = prio - math.sqrt(d2)
                if best_score == nil or score > best_score then best, best_score = u, score end
            end
        end
    end
    return best ~= nil and builder:help(best) == true
end

local function help_a_plant(builder)
    local x, z = at(builder)
    local best, best_score
    for pid, plant in pairs(plants) do
        if alive(plant) and me.tick >= (no_guard[pid] or 0) then
            local px, pz = at(plant)
            local pm = plant_menu(plant.type)
            local score = (pm.is_t2 and 500 or 0) - math.sqrt(distance2(x, z, px, pz))
            if best_score == nil or score > best_score then best, best_score = plant, score end
        end
    end
    if best ~= nil then return builder:guard(best) == true end
    return false
end

local still = {}
local function unstick(builder)
    local id = builder.id
    local x, z = at(builder)
    local entry = still[id]
    if entry == nil or distance2(x, z, entry.x, entry.z) > 24 * 24 or free(builder) then
        still[id] = { x = x, z = z, tick = me.tick }
        return
    end
    if me.tick - entry.tick < 20 * SECOND then return end
    entry.tick = me.tick
    for i = 1, #rising do
        local u = rising[i]
        if alive(u) then
            local ux, uz = at(u)
            if distance2(x, z, ux, uz) < 220 * 220 then return end
        end
    end
    builder:stop()
    busy_until[id] = me.tick + SECOND
end

local function drop_failed_yard(id)
    for i = #yards, 1, -1 do
        local y = yards[i]
        if y.by == id and y.built ~= true then
            local started = false
            for j = 1, #rising do
                local ux, uz = at(rising[j])
                if distance2(ux, uz, y.x, y.z) < 100 * 100 then started = true break end
            end
            if not started then
                bad_sites[#bad_sites + 1] = { x = y.x, z = y.z, till = me.tick + 240 * SECOND }
                table.remove(yards, i)
            end
        end
    end
end

local function task(builder, is_commander)
    local id = builder.id
    if (busy_until[id] or 0) > me.tick then return end
    if not free(builder) then return end
    local menu = builder_menu(builder.type)
    local is_t2 = is_t2_constructor(builder.type)
    helping[id] = nil
    drop_failed_yard(id)
    for i = 1, #spots do
        if spots[i].by == id then spots[i].by = nil end
    end
    local reach = is_commander and (counts.plant == 0 and 1500 or 800) or 100000
    busy_until[id] = me.tick + 2 * SECOND

    -- 1. Opening sequence: 3 Mex -> 2 Energy -> First Factory.
    if counts.mex < 3 and try_mex(builder, menu, reach) then return end
    if counts.energy < 2 and try_energy(builder, menu) then return end
    if working_plants() + plant_orders_now() == 0 and try_plant(builder, menu, false) then return end

    -- 2. Emergency energy stall recovery (always #1 priority once factory exists).
    if energy_stalling() and try_energy(builder, menu) then return end

    -- 3. Early Radar Tower for full weapon range.
    if counts.radar == 0 and counts.mex >= 3 and counts.energy >= 2 and try_radar(builder, menu) then return end

    -- 4. T2 Constructor high-value jobs: Fusion, Anti-Nuke, Moho Mex upgrades, LRPC!
    if is_t2 then
        if energy_short() and try_energy(builder, menu) then return end
        if try_strategic(builder, menu) then return end
        if try_moho_upgrade(builder, menu) then return end
        if energy_income() < 1200 and num(me.metal) > 500 and try_energy(builder, menu) then return end
        if try_maker(builder, menu) then return end
    end

    -- 5. Early rapid metal expansion by T1 builders.
    if not is_commander and counts.mex < 10 and num(me.energy) > num(me.energy_storage) * 0.15
        and try_mex(builder, menu, 3200) then return end

    -- 6. Deliberate T2 Factory transition!
    if not is_commander and counts.t2_plant == 0 and try_plant(builder, menu, true) then return end
    -- Assist any T2 lab / Fusion going up!
    if help_a_build(builder, is_commander and 800 or 1600) then
        helping[id] = true
        busy_until[id] = me.tick + 10 * SECOND
        return
    end

    -- 7. Active battlefield wreck reclamation (free metal!).
    if not is_commander and try_reclaim(builder, 1600) then return end

    -- 8. Defenses & second Radar.
    if (counts.mex >= math.min(4, math.floor(#spots / 3)) or metal_map()) and counts.energy >= 3
        and try_defence(builder, menu, is_commander and 700 or 3000) then return end
    if try_radar(builder, menu) then return end

    -- 9. Energy, Converters, Storage.
    if energy_short() and try_energy(builder, menu) then return end
    if counts.plant > 0 and is_commander and try_maker(builder, menu) then return end
    if try_store(builder, menu) then return end

    -- 10. Repair damaged Commander / factories near home.
    if not is_commander and try_repair(builder, 1200) then return end

    -- 11. Floating metal: build more factories or boost existing ones.
    if metal_floating() then
        if try_plant(builder, menu, false) then return end
        if counts.plant > 0 and not is_commander and id % 2 == 0 and help_a_plant(builder) then
            helping[id] = true
            busy_until[id] = me.tick + 20 * SECOND
            return
        end
    end

    -- 12. Ongoing expansion: two builders in three claim distant metal, third grows home eco.
    if not is_commander and id % 3 == 2 and counts.builder > 2 then reach = 3000 end
    if try_mex(builder, menu, reach) then return end
    if counts.plant > 0 and try_maker(builder, menu) then return end
    if try_plant(builder, menu, false) then return end
    if counts.plant > 1 and #menu.makers > 0 and energy_income() < 3000 and id % 3 == 2
        and overflow < 40 and num(me.metal) > 150 and try_energy(builder, menu) then return end
    if metal_floating() and try_energy(builder, menu) then return end
    if help_a_plant(builder) then
        helping[id] = true
        busy_until[id] = me.tick + 20 * SECOND
    end
end

-- ---------------------------------------------------------------------------
-- Combined-Arms Factory Production

local function constructors_wanted()
    if easy() then return 2 end
    return math.min(hard() and 10 or 6, 2 + counts.plant + math.floor(metal_income() / 7))
end

local function pick_affordable(list, max_cost)
    if #list == 0 then return nil end
    local allowed = 0
    for i = 1, #list do
        if field(list[i], "buildcostmetal") <= max_cost then allowed = i end
    end
    if allowed == 0 then allowed = 1 end
    local low = math.max(1, allowed - 2)
    return list[low + brain.random(allowed - low + 1) - 1]
end

local function produce(plant)
    if not free(plant) then return end
    local menu = plant_menu(plant.type)
    local income = metal_income()

    -- T2 factories ALWAYS prioritize their first 2 T2 Constructors immediately!
    if menu.is_t2 and #menu.constructors > 0 and counts.t2_builder < (hard() and 3 or 2) then
        if plant:queue(menu.constructors[1]) == true then
            counts.builder = counts.builder + 1
            counts.t2_builder = counts.t2_builder + 1
            return
        end
    end

    -- T1 factories keep constructor count healthy.
    if not menu.is_t2 and #menu.constructors > 0 and counts.builder < constructors_wanted() then
        local fighting = count_of(reserve) + count_of(army) + count_of(raiders)
        local first = hard() and 3 or 2
        if counts.builder < first or metal_floating() or fighting >= 3 * (counts.builder - first + 1) then
            if plant:queue(menu.constructors[1]) == true then
                counts.builder = counts.builder + 1
                return
            end
        end
    end

    -- Once we have a working T2 lab and aren't floating metal, throttle T1 combat spam
    -- so metal flows into superior T2 units & Moho/Fusion upgrades.
    if not menu.is_t2 and not menu.is_air and counts.t2_plant > 0 and not metal_floating()
        and num(me.metal) < num(me.metal_storage) * 0.30 then
        return
    end

    if #menu.combat == 0 then return end
    local max_cost = 100 + income * (menu.is_t2 and 90 or 55)

    -- Air Plant composition: Fighters to counter enemy air, Bombers/Gunships to strike economy!
    if menu.is_air then
        local want_fighter = (#menu.fighters > 0) and
            (count_of(air_fighters) < math.max(2, enemy_aircraft) or #menu.bombers == 0)
        local pick = want_fighter and pick_affordable(menu.fighters, max_cost)
            or pick_affordable(menu.bombers, max_cost)
            or pick_affordable(menu.combat, max_cost)
        if pick ~= nil then plant:queue(pick) end
        return
    end

    -- Ground Plant combined-arms mix:
    --   1. Mobile AA if enemy has aircraft
    --   2. Early Raiders for map control & mex sniping
    --   3. Artillery / Skirmishers if enemy has static defenses
    --   4. Heavy Assault spearhead
    local roll = brain.random(100)
    local pick
    if enemy_aircraft > 0 and #menu.aa > 0 and roll <= 22 then
        pick = pick_affordable(menu.aa, max_cost)
    elseif not menu.is_t2 and #menu.raiders > 0 and count_of(raiders) < (hard() and 6 or 3) and roll <= 45 then
        pick = pick_affordable(menu.raiders, max_cost)
    elseif enemy_defences >= 3 and #menu.artillery > 0 and roll <= 35 then
        pick = pick_affordable(menu.artillery, max_cost)
    elseif #menu.skirmishers > 0 and roll <= 55 then
        pick = pick_affordable(menu.skirmishers, max_cost)
    elseif #menu.assault > 0 then
        pick = pick_affordable(menu.assault, max_cost)
    end
    pick = pick or pick_affordable(menu.combat, max_cost)
    if pick ~= nil then plant:queue(pick) end
end

-- ---------------------------------------------------------------------------
-- Intelligence, Threat Map Update, and Role-Aware Targeting

local enemies = {}
local enemies_at = -1000
local out_of_reach = {}
local sent_after = {}

local function look_at_enemies()
    if me.tick - enemies_at < math.floor(2.5 * SECOND) then return end
    enemies_at = me.tick
    enemies = {}
    clear_threat()
    enemy_aircraft = 0
    enemy_defences = 0
    enemy_has_nuke = false

    local friends = {}
    local rows = me:players()
    for i = 1, #rows do
        if rows[i].allied == true then friends[rows[i].player] = true end
    end

    game.units:each(function(unit)
        if unit.alive == true and unit.owner ~= me.player and friends[unit.owner] ~= true and unit.type ~= nil then
            local rec = unit.type
            local x, z = at(unit)
            local flies = rec.canfly == true
            local is_def = is_defence(rec)
            local is_eco = is_mex(rec) or energy_output(rec) > 0 or is_maker(rec)
            local is_bld = rec.builder == true and not structure(rec) and rec.commander ~= true
            local is_fac = structure(rec) and rec.builder == true
            if flies and rec.canattack == true then enemy_aircraft = enemy_aircraft + 1 end
            if is_def then enemy_defences = enemy_defences + 1 end
            if is_nuke(rec) then enemy_has_nuke = true end

            -- Populate Ground & Air threat grids.
            if is_def then
                local gk = gun_kind(rec)
                local w = math.max(120, field(rec, "buildcostmetal") * 0.6)
                if gk == "air" then
                    add_threat(air_threat, x, z, w, 0.5)
                else
                    add_threat(ground_threat, x, z, w, 0.45)
                end
            elseif rec.canattack == true then
                local w = math.max(30, field(rec, "buildcostmetal") * 0.25)
                if flies then
                    if combat_role(rec) == "fighter" then add_threat(air_threat, x, z, w, 0.3) end
                else
                    add_threat(ground_threat, x, z, w, 0.25)
                    if combat_role(rec) == "aa" then add_threat(air_threat, x, z, w * 1.2, 0.35) end
                end
            end

            enemies[#enemies + 1] = {
                unit = unit, id = unit.id, x = x, z = z,
                flies = flies, is_def = is_def, is_eco = is_eco,
                is_bld = is_bld, is_fac = is_fac,
                is_com = rec.commander == true,
                cost = field(rec, "buildcostmetal"),
            }
        end
    end)
end

-- Role-aware target selection:
--   * Raiders hunt low-threat enemy Mexes & Constructors (avoiding heavy defenses!)
--   * Artillery focuses static defenses & factories
--   * Bombers/Gunships strike low-AA-threat high-value eco (Fusions, Labs, Mexes)
--   * Fighters intercept enemy aircraft
--   * Main army focuses nearby threats and enemy production/economy
local function target_for(unit, role)
    look_at_enemies()
    local x, z = at(unit)
    local flier = unit.type ~= nil and unit.type.canfly == true
    local best, best_score
    for i = 1, #enemies do
        local e = enemies[i]
        if (out_of_reach[e.id] or 0) <= me.tick and alive(e.unit) then
            local ok = true
            if role == "fighter" then
                ok = e.flies
            elseif not flier then
                ok = not e.flies
            end
            if ok then
                local d = math.sqrt(distance2(x, z, e.x, e.z))
                local score = -d
                if role == "raider" then
                    local th = ground_threat_at(e.x, e.z)
                    if e.is_eco or e.is_bld then score = score + 900 end
                    if e.is_def then score = score - 1200 end
                    score = score - th * 8
                elseif role == "bomber" then
                    local ath = air_threat_at(e.x, e.z)
                    if e.is_fac or (e.is_eco and e.cost >= 300) then score = score + 1400
                    elseif e.is_eco or e.is_bld then score = score + 700
                    elseif e.is_com then score = score + 1000 end
                    score = score - ath * 10
                elseif role == "artillery" then
                    if e.is_def then score = score + 1000
                    elseif e.is_fac then score = score + 700 end
                else
                    if e.is_fac or e.is_com then score = score + 350
                    elseif e.is_eco then score = score + 200 end
                end
                if best_score == nil or score > best_score then
                    best, best_score = e.unit, score
                end
            end
        end
    end
    return best
end

local function send(unit, role)
    role = role or (unit.type ~= nil and combat_role(unit.type) or "assault")
    local target = target_for(unit, role)
    if target ~= nil then
        unit:attack(target)
        local x, z = at(unit)
        sent_after[unit.id] = {
            target = target, id = target.id, x = x, z = z,
            tick = me.tick, health = num(target.health_percent),
        }
    elseif role == "fighter" then
        unit:patrol(rally)
        sent_after[unit.id] = nil
    else
        unit:move(enemy_base)
        sent_after[unit.id] = nil
    end
end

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

-- ---------------------------------------------------------------------------
-- Wave, Raiding, and Air Wing Coordination

local function wave_size()
    local first, more, most = 6, 4, 28
    if easy() then first, more, most = 12, 6, 26 end
    if me.difficulty == "medium" then first, more, most = 9, 5, 28 end
    return math.min(first + waves * more, most)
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
    look_at_enemies()
    -- Launch main wave when ready or overdue.
    local waiting = count_of(reserve)
    local late = me.tick - last_wave > (hard() and 120 or 210) * SECOND
    if waiting >= wave_size() or (waiting >= 4 and late and waves > 0) then launch_wave() end

    -- Fast raiders: harass continuously once we have a small pack of 2+!
    local raider_count = count_of(raiders)
    local asked = 0
    for id, unit in pairs(raiders) do
        if not alive(unit) then
            raiders[id], sent_after[id] = nil, nil
        elseif raider_count >= 2 and asked < 12 and (free(unit) or stuck(unit)) then
            send(unit, "raider")
            asked = asked + 1
        end
    end

    -- Air wing: Fighters intercept enemy air; Bombers/Gunships strike once 2+ are ready.
    for id, unit in pairs(air_fighters) do
        if not alive(unit) then
            air_fighters[id], sent_after[id] = nil, nil
        elseif asked < 24 and (free(unit) or (enemy_aircraft > 0 and me.tick % (5 * SECOND) < STEP)) then
            send(unit, "fighter")
            asked = asked + 1
        end
    end
    local striker_count = count_of(air_strikers)
    for id, unit in pairs(air_strikers) do
        if not alive(unit) then
            air_strikers[id], sent_after[id] = nil, nil
        elseif striker_count >= (hard() and 2 or 3) and asked < 32 and free(unit) then
            send(unit, "bomber")
            asked = asked + 1
        end
    end

    -- Main army units.
    for id, unit in pairs(army) do
        if not alive(unit) then
            army[id], sent_after[id] = nil, nil
        elseif asked < 44 and (free(unit) or stuck(unit)) then
            send(unit)
            asked = asked + 1
        end
    end
end

-- ---------------------------------------------------------------------------
-- Commander Micro

local fleeing_until = 0

local function go_home()
    commander:move({ x = math.floor(base.x), z = math.floor(base.z) })
    fleeing_until = me.tick + 12 * SECOND
    busy_until[commander.id] = fleeing_until
end

local function mind_commander()
    if not alive(commander) or base == nil then return end
    local x, z = at(commander)
    local away2 = distance2(x, z, base.x, base.z)
    local enemy = me:nearest_enemy(commander.x, commander.z)
    if enemy ~= nil and enemy.alive == true then
        local ex, ez = at(enemy)
        local d2 = distance2(x, z, ex, ez)
        local other_com = enemy.type ~= nil and enemy.type.commander == true
        if other_com then
            if d2 <= 520 * 520 and me.tick >= fleeing_until then
                for _, guard in pairs(reserve) do
                    if alive(guard) then guard:attack(enemy) end
                end
                if away2 > 200 * 200 then
                    go_home()
                else
                    local far = math.max(math.sqrt(d2), 1)
                    commander:move({ x = math.floor(x + (x - ex) / far * 400), z = math.floor(z + (z - ez) / far * 400) })
                    fleeing_until = me.tick + 8 * SECOND
                    busy_until[commander.id] = fleeing_until
                end
            end
            return
        end
        if d2 <= 240 * 240 and num(me.energy) >= 500 then
            commander:dgun(enemy)
            return
        end
    end
    if me.tick < fleeing_until then return end
    local health = num(commander.health_percent)
    if health > 0 and health <= 1 then health = health * 100 end
    if health > 0 and health < 60 and away2 > 220 * 220 then
        go_home()
    elseif counts.plant > 0 and away2 > 1000 * 1000 then
        go_home()
    end
end

-- ---------------------------------------------------------------------------
-- Main periodic step

local function step()
    if not prepare() then return end
    look_at_rising()
    if alive(commander) then
        unstick(commander)
        task(commander, true)
    end
    for id, builder in pairs(builders) do
        if alive(builder) then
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
    mind_guns()
    review_army()
    mind_commander()
    if DEBUG and me.tick % (60 * SECOND) < STEP then
        print(string.format(
            "mex %d(moho %d) E %d plants %d(T2:%d Air:%d) bld %d(T2:%d) def %d rad %d | M %.0f +%.1f | E %.0f +%.0f | raid %d res %d army %d air %d/%d",
            counts.mex, counts.moho_mex, counts.energy, counts.plant, counts.t2_plant, counts.air_plant,
            counts.builder, counts.t2_builder, counts.defence, counts.radar,
            num(me.metal), metal_income(), num(me.energy), energy_income(),
            count_of(raiders), count_of(reserve), count_of(army), count_of(air_fighters), count_of(air_strikers)
        ))
    end
end

-- ---------------------------------------------------------------------------
-- Event hooks

local function spot_at(x, z)
    for i = 1, #spots do
        if math.abs(spots[i].x - x) < 40 and math.abs(spots[i].z - z) < 40 then return spots[i] end
    end
    return nil
end

local function geo_at(x, z)
    for i = 1, #geo_spots do
        if distance2(geo_spots[i].x, geo_spots[i].z, x, z) < 72 * 72 then return geo_spots[i] end
    end
    return nil
end

function hooks.onUnitFinished(unit, maker)
    if maker ~= nil and stalled[maker.id] ~= nil then stalled[maker.id] = 0 end
    local rec = unit.type
    if rec == nil or unit.alive ~= true or kinds[unit.id] ~= nil then return end
    if rec.commander == true then
        commander = unit
        return
    end
    local id = unit.id
    if is_mex(rec) then
        local moho = is_moho_mex(rec)
        kinds[id] = moho and "moho_mex" or "mex"
        counts.mex = counts.mex + 1
        if moho then counts.moho_mex = counts.moho_mex + 1 end
        mex_units[id] = unit
        local x, z = at(unit)
        local spot = spot_at(x, z)
        if spot ~= nil then spot.held, spot.moho = id, moho end
    elseif is_plant(rec) then
        local pm = plant_menu(rec)
        kinds[id] = pm.is_air and "air_plant" or (pm.is_t2 and "t2_plant" or "t1_plant")
        counts.plant = counts.plant + 1
        if pm.is_air then counts.air_plant = counts.air_plant + 1
        elseif pm.is_t2 then counts.t2_plant = counts.t2_plant + 1
        else counts.t1_plant = counts.t1_plant + 1 end
        plants[id] = unit
        local x, z = at(unit)
        local nearest, nearest_d
        for i = 1, #yards do
            local y = yards[i]
            if y.built ~= true then
                local d = distance2(x, z, y.x, y.z)
                if nearest_d == nil or d < nearest_d then nearest, nearest_d = i, d end
            end
        end
        if nearest ~= nil and nearest_d < 200 * 200 then table.remove(yards, nearest) end
        yards[#yards + 1] = { x = x, z = z, tick = me.tick, built = true, id = id }
    elseif is_maker(rec) then
        kinds[id] = "maker"
        add_maker(unit)
    elseif store_kind(rec) ~= nil then
        kinds[id] = "store"
        stores = stores + 1
    elseif is_radar(rec) then
        kinds[id], counts.radar = "radar", counts.radar + 1
    elseif is_antinuke(rec) then
        kinds[id], counts.antinuke = "antinuke", counts.antinuke + 1
        antinukes[id] = unit
        unit:stockpile(3)
    elseif is_nuke(rec) then
        kinds[id], counts.nuke = "nuke", counts.nuke + 1
        silos[id] = unit
        unit:stockpile(1)
    elseif is_lrpc(rec) then
        kinds[id], counts.lrpc = "lrpc", counts.lrpc + 1
    elseif is_defence(rec) then
        kinds[id], counts.defence = "defence", counts.defence + 1
        local x, z = at(unit)
        guns[id] = { x = x, z = z, kind = gun_kind(rec) }
        for bid, order in pairs(gun_orders) do
            if distance2(x, z, order.x, order.z) < 48 * 48 then gun_orders[bid] = nil end
        end
    elseif is_geo_plant(rec) or energy_output(rec) > 0 then
        kinds[id], counts.energy = "energy", counts.energy + 1
        if is_geo_plant(rec) then
            local x, z = at(unit)
            local g = geo_at(x, z)
            if g ~= nil then g.held = id end
        end
    elseif is_constructor(rec) then
        local t2 = is_t2_constructor(rec)
        kinds[id] = t2 and "t2_builder" or "builder"
        builders[id] = unit
        if rally ~= nil and base ~= nil then
            local x, z = at(unit)
            local dx, dz = rally.x - x, rally.z - z
            local far = math.max(math.sqrt(dx * dx + dz * dz), 1)
            unit:move({ x = math.floor(x + dx / far * 220), z = math.floor(z + dz / far * 220) })
            busy_until[id] = me.tick + 5 * SECOND
        end
    elseif is_combat(rec) then
        local role = combat_role(rec)
        kinds[id] = "combat"
        if role == "fighter" then
            air_fighters[id] = unit
            if rally ~= nil then unit:patrol(rally) end
        elseif role == "bomber" then
            air_strikers[id] = unit
            if rally ~= nil then unit:move(rally) end
        elseif role == "raider" and not air_war and count_of(raiders) < (hard() and 6 or 3) then
            raiders[id] = unit
            if rally ~= nil then unit:move(rally) end
        else
            reserve[id] = unit
            if rally ~= nil then unit:move(rally) end
        end
    end
end

function hooks.onUnitDestroyed(unit, _, wreck)
    -- Record reclaimable wrecks from ANY destroyed unit on the battlefield!
    if wreck ~= nil and wreck.x ~= nil and wreck.z ~= nil and #wrecks < 80 then
        local wx, wz = num(wreck.x), num(wreck.z)
        if base ~= nil and distance2(wx, wz, base.x, base.z) < 2800 * 2800 then
            wrecks[#wrecks + 1] = { x = wx, z = wz, retry = 0, till = me.tick + 300 * SECOND }
        end
    end

    local id = unit.id
    local kind = kinds[id]
    if kind == nil then return end
    kinds[id] = nil
    if kind == "mex" or kind == "moho_mex" then
        counts.mex = math.max(0, counts.mex - 1)
        if kind == "moho_mex" then counts.moho_mex = math.max(0, counts.moho_mex - 1) end
        mex_units[id] = nil
        for i = 1, #spots do
            if spots[i].held == id then
                -- If reclaimed by our own T2 builder, make it available right away!
                spots[i].held, spots[i].moho = nil, false
                spots[i].retry = (ground_threat_at(spots[i].x, spots[i].z) > 60) and (me.tick + 120 * SECOND) or 0
            end
        end
    elseif kind == "t1_plant" or kind == "t2_plant" or kind == "air_plant" then
        counts.plant = math.max(0, counts.plant - 1)
        if kind == "t1_plant" then counts.t1_plant = math.max(0, counts.t1_plant - 1)
        elseif kind == "t2_plant" then counts.t2_plant = math.max(0, counts.t2_plant - 1)
        else counts.air_plant = math.max(0, counts.air_plant - 1) end
        plants[id], stalled[id] = nil, nil
        for i = #yards, 1, -1 do
            if yards[i].id == id then table.remove(yards, i) end
        end
    elseif kind == "maker" then
        drop_maker(id)
    elseif kind == "store" then
        stores = math.max(0, stores - 1)
    elseif kind == "radar" then
        counts.radar = math.max(0, counts.radar - 1)
    elseif kind == "antinuke" then
        counts.antinuke, antinukes[id] = math.max(0, counts.antinuke - 1), nil
    elseif kind == "nuke" then
        counts.nuke, silos[id] = math.max(0, counts.nuke - 1), nil
    elseif kind == "lrpc" then
        counts.lrpc = math.max(0, counts.lrpc - 1)
    elseif kind == "defence" then
        counts.defence, guns[id] = math.max(0, counts.defence - 1), nil
    elseif kind == "energy" then
        counts.energy = math.max(0, counts.energy - 1)
        for i = 1, #geo_spots do
            if geo_spots[i].held == id then
                geo_spots[i].held, geo_spots[i].retry = nil, me.tick + 120 * SECOND
            end
        end
    elseif kind == "builder" or kind == "t2_builder" then
        counts.builder = math.max(0, counts.builder - 1)
        if kind == "t2_builder" then counts.t2_builder = math.max(0, counts.t2_builder - 1) end
        builders[id] = nil
    else
        reserve[id], army[id], raiders[id] = nil, nil, nil
        air_fighters[id], air_strikers[id], sent_after[id] = nil, nil, nil
    end
end

-- Smart base defense: send nearby reserve units (not the whole map) and log attack hotspots.
function hooks.onUnitDamaged(unit, attacker, _, kind)
    if kind ~= "weapon" or attacker == nil or attacker.alive ~= true then return end
    if me.tick - last_alarm < 3 * SECOND then return end
    local part = kinds[unit.id]
    if part == "combat" then return end
    last_alarm = me.tick
    local ux, uz = at(unit)
    if #hits < 40 then
        hits[#hits + 1] = { x = ux, z = uz, till = me.tick + 180 * SECOND }
        gun_metal = gun_metal + (hard() and 18 or 9)
    end
    local attacker_flies = attacker.type ~= nil and attacker.type.canfly == true
    if attacker_flies then
        for _, f in pairs(air_fighters) do
            if alive(f) then f:attack(attacker) end
        end
        return
    end
    local sent = 0
    for _, guard in pairs(reserve) do
        if alive(guard) and sent < 8 then
            local gx, gz = at(guard)
            if distance2(gx, gz, ux, uz) < 1600 * 1600 then
                guard:attack(attacker)
                sent = sent + 1
            end
        end
    end
end

function hooks.onCommandDone(unit, _, result)
    if result ~= "failed" or (kinds[unit.id] ~= "builder" and kinds[unit.id] ~= "t2_builder" and unit ~= commander) then
        return
    end
    no_help[unit.id] = me.tick + 60 * SECOND
    for i = 1, #spots do
        local spot = spots[i]
        if spot.by == unit.id and spot.held == nil then
            spot.by, spot.retry = nil, me.tick + 180 * SECOND
        end
    end
end

function hooks.onUnitIdle(unit)
    if not ready or not alive(unit) then return end
    if army[unit.id] ~= nil then send(unit)
    elseif raiders[unit.id] ~= nil and count_of(raiders) >= 2 then send(unit, "raider")
    elseif air_fighters[unit.id] ~= nil then send(unit, "fighter") end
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
