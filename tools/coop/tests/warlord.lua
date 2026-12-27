-- SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
-- SPDX-License-Identifier: GPL-3.0-only

-- Run from the repository root with Lua 5.4. The harness binds local decisions
-- inside a fresh brain per scenario. No test hooks run in the packaged brain.
local path = arg[1] or "brains/warlord/brain.lua"
local file = assert(io.open(path))
local source = file:read("a")
file:close()
local prefix, replaced = source:gsub("return hooks%s*$", "")
assert(replaced == 1)
local setup = [[
me = { tick = 600, difficulty = "hard", player = 1, metal = 500, metal_produced = 1 }
function me:players() return { {player = 2, allied = true} } end
brain = {random = function(n) return n end}
game = {units = {}, map = {world_width = 6000, world_height = 6000}}
local contacts = {}
function game.units:each(fn) for _, contact in ipairs(contacts) do fn(contact) end end
base = {x = 500, z = 500}
ready = true
weapons = {
    gun = {range = 250, damage = function() return 10 end},
    bomb = {dropped = true}
}
local function mock(id, x, record)
    local u = {id = id, owner = 3, alive = true, x = x, z = 500, type = record}
    function u:head_order() return self.order end
    function u:attack(target) self.target, self.order = target, "attack" end
    function u:patrol() self.target, self.order = nil, "patrol" end
    function u:queue(record) self.queued = record return true end
    return u
end
local function fleet(n, role)
    for i = 1, n do
        planes[i], roles[i] = mock(i, 500, {}), role
        planes[i].owner = 1
    end
end
local function mine(id, x)
    return mock(id, x, {unitname = "mine", bmcode = 0, extractsmetal = 1})
end
]]
local failed, total = 0, 0
local function check(name, scenario)
    total = total + 1
    local run = assert(load(prefix .. setup .. scenario, name, "t", setmetatable({}, {__index = _G})))
    local ok, err = pcall(run)
    if not ok then failed = failed + 1 end
    print(name, ok and "pass" or err)
end
check("factory respects current income", [[
local factory = mock(1, 500, {unitname = "plant"})
local cheap = {unitname = "light", buildcostmetal = 60, maxdamage = 100, weapon1 = "gun"}
local heavy = {unitname = "heavy", buildcostmetal = 900, maxdamage = 9000, weapon1 = "gun"}
plant_menus.plant = {constructors = {}, combat = {cheap, heavy}}
produce(factory)
assert(factory.queued == cheap)
me.metal_produced = 30
produce(factory)
assert(factory.queued == heavy)
]])
check("allied planes do not trigger anti-air production", [[
contacts[1] = mock(21, 600, {unitname = "ally", canfly = true, canattack = true})
contacts[1].owner = 2
contacts[2] = mock(22, 700, contacts[1].type)
look_at_enemies()
mind_guns()
assert(enemy_aircraft == 1)
]])
check("intercept bombers ahead of scouts and return when they leave", [[
fleet(1, "fighter")
contacts[1] = mock(11, 550, {unitname = "scout", canfly = true})
mind_planes()
assert(planes[1].target == contacts[1])
contacts[2] = mock(12, 850, {unitname = "bomber", canfly = true, canattack = true, weapon1 = "bomb"})
me.tick = 720
mind_planes()
assert(planes[1].target == contacts[2])
contacts[1].x, contacts[2].x, me.tick = 4000, 4500, 840
mind_planes()
assert(planes[1].order == "patrol")
]])
check("late strike fits shrinking army", [[
fleet(6, "bomber")
planes[7], planes[8], roles[7], roles[8] = mock(7,500,{}), mock(8,500,{}), "fighter", "fighter"
more.strikes = 5
contacts[1] = mine(20, 1600)
mind_planes()
assert(planes[1].target == contacts[1])
]])
check("medium can launch a second strike", [[
me.difficulty = "medium"
fleet(6, "bomber")
more.strikes = 1
contacts[1] = mine(20, 1600)
mind_planes()
assert(planes[1].target == contacts[1])
]])
check("failed strike expires and can retry", [[
fleet(6, "bomber")
contacts[1] = mine(20, 1600)
mind_planes()
assert(planes[1].target == contacts[1])
me.tick = 2460
mind_planes()
local retry = strike_off[20]
assert(retry == 6060 and planes[1].order == "patrol")
me.tick = 2520
mind_planes()
assert(strike_off[20] == retry)
me.tick = retry
mind_planes()
assert(strike and strike.till > me.tick and planes[1].target == contacts[1])
]])
check("short raid with defender priority and detour limit", [[
local tank = mock(1, 500, {})
contacts[1] = mock(10, 1000, {unitname = "storage", bmcode = 0})
contacts[2] = mine(11, 1100)
assert(target_for(tank) == contacts[2])
contacts[3] = mock(12, 800, {unitname = "turret", canattack = true})
me.tick = 720
assert(target_for(tank) == contacts[3])
contacts[3].alive, contacts[2].x, me.tick = false, 1300, 840
assert(target_for(tank) == contacts[1])
]])
check("idle notification respects support delay", [[
local gun = mock(1, 500, {})
reserve[1], roles[1] = gun, "support"
contacts[1] = mine(11, 1100)
launch_wave()
hooks.onUnitIdle(gun)
assert(gun.target == nil)
me.tick = 780
review_army()
assert(gun.target == contacts[1])
]])
check("no attack before the first six bombers", [[
fleet(5, "bomber")
contacts[1] = mine(11, 1100)
mind_planes()
assert(planes[1].order == "patrol" and more.strikes == 0)
]])
check("ground troops ignore aircraft and allies", [[
contacts[1] = mock(21, 600, {unitname = "fighter", canfly = true, canattack = true})
contacts[2] = mine(22, 650)
contacts[2].owner = 2
contacts[3] = mine(23, 1100)
assert(target_for(mock(1, 500, {})) == contacts[3])
]])
check("no metal left for an aircraft", [[
me.metal = 50
local factory = mock(1, 500, {})
produce_plane(factory, {air = {{unitname = "bomber", weapon1 = "bomb", canfly = true}}})
assert(factory.queued == nil)
]])
print(total - failed, "of", total, "passed")
assert(failed == 0)
