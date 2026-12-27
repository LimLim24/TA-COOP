-- SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
-- SPDX-License-Identifier: GPL-3.0-only

-- Lua 5.4, from the repository root. Exercise the actual decision functions
-- against deterministic units in a separate environment for each case.
local file = assert(io.open("brains/warlord/brain.lua"))
local source, count = file:read("a"):gsub("return hooks%s*$", "")
file:close()
assert(count == 1)
local setup = [[
return function()
me = {tick = 900, difficulty = "hard", player = 1}
function me:players() return {{player = 2, allied = true}} end
game = {units = {}}
weapons = {}
local contacts = {}
function game.units:each(fn) for _, u in ipairs(contacts) do fn(u) end end
base, enemy_base, rally = {x=0,z=0}, {x=4000,z=0}, {x=300,z=0}
ready = true
local function mock(id, x, record)
    local u = {id=id, x=x, z=0, alive=true, owner=3, type=record or {}}
    function u:attack(t) self.target = t end
    function u:move(t) self.target = t end
    function u:head_order() return "Attack" end
    return u
end
local function squad(n)
    for i=1,n do
        reserve[i], roles[i] = mock(i, 300+i*50), "front"
        reserve[i].owner = 1
    end
end
local function aimed(t)
    local n = 0
    for _,unit in pairs(reserve) do if unit.target == t then n=n+1 end end
    return n
end
local function ore(x,metal)
    return {x=x,z=0,metal=metal,retry=0}
end
contacts[1] = mock(20, 2100, {bmcode=0, extractsmetal=1})
]]
local function check(name, scenario)
    assert(load(source .. setup .. scenario .. "\nend", name, "t", setmetatable({}, {__index=_G})))()()
    print("PASS", name)
end
check("commander prefers local ore but will use distant deposit", [[
spots = {ore(650,2000), ore(300,800)}
assert(nearest_spot(0,0,1500,mock(1,0),true) == spots[2])
spots[2].held = 5
assert(nearest_spot(0,0,1500,mock(1,0),true) == spots[1])
]])
check("contested metal and recent fire", [[
spots = {ore(1500,2000), ore(600,2000)}
counts.mex = 4
local builder = mock(2,1000)
assert(nearest_spot(1000,0,3000,builder,false) == spots[2])
spots[1].x = 1480
assert(nearest_spot(1000,0,3000,builder,false) == spots[1])
hits[1] = {x=1480,z=0,till=1000}
assert(nearest_spot(1000,0,3000,builder,false) == spots[2])
]])
check("raid pair counts toward first wave", [[
squad(4)
review_army()
assert(aimed(contacts[1]) == 2 and waves == 0)
for i=5,8 do reserve[i], roles[i] = mock(i, 500), "front" end
review_army()
assert(waves == 1 and count_of(army) == 8 and next(more.pair) == nil)
]])
check("no raids against protected metal or friends", [[
squad(5)
contacts[2] = mock(21, 2200, {canattack=true})
review_army()
assert(aimed(nil) == 5)
contacts[2].alive, contacts[1].owner, me.tick = false, 2, 1200
review_army()
assert(aimed(nil) == 5)
]])
check("timed return and home emergency", [[
squad(5)
review_army()
me.tick = 1950
review_army()
assert(aimed(rally) == 2)
me.tick = 2400
review_army()
local attacker = mock(22,500)
hooks.onUnitDamaged(mock(23,400),attacker,nil,"weapon")
assert(aimed(attacker) == 5 and next(more.pair) == nil)
]])
check("closest three respond then break pursuit", [[
squad(7)
local attacker = mock(22,1600)
hooks.onUnitDamaged(mock(23,1500),attacker,nil,"weapon")
assert(aimed(attacker) == 3 and reserve[5].target and reserve[6].target and reserve[7].target)
attacker.x = 2400
review_army()
assert(aimed(rally) == 3 and next(more.responders) == nil)
]])
check("medium, islands and disabled raids leave reserves together", [[
squad(5)
me.difficulty = "medium"
review_army()
assert(aimed(nil) == 5)
me.difficulty, air_war = "hard", true
review_army()
assert(aimed(nil) == 5)
air_war, more.raids = false, false
review_army()
assert(aimed(nil) == 5)
]])
