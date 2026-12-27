-- SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
-- SPDX-License-Identifier: GPL-3.0-only

-- Run from the repository root with Lua 5.4. An optional path tests a baseline.
local file = assert(io.open(arg[1] or "brains/warlord/brain.lua"))
local source, n = file:read("a"):gsub("return hooks%s*$", "")
file:close()
assert(n == 1)
local run = assert(load(source .. [[
return function(baseline)
    me = { difficulty = "hard", metal_produced = 5 }
    local roll = 1
    brain = { random = function(limit) assert(limit == 1000) return roll end }
    local function damage() return 10 end
    weapons = {
        gun = { range = 250, damage = damage },
        rocket = { range = 600, guidance = true, tracks = true, damage = damage },
    }
    local tank = {unitname="tank", weapon1="gun", buildcostmetal=90, maxdamage=100}
    local truck = {unitname="truck", weapon1="rocket", buildcostmetal=100, maxdamage=500}
    local factory = {id=50, type={unitname="plant"}}
    function factory:head_order() return nil end
    function factory:queue(record) self.choice = record return true end
    plant_menus.plant = {constructors={}, combat={tank, truck}}
    for i=1,5 do
        reserve[i] = {id=i, alive=true}
        roles[i] = i == 5 and "sky" or "front"
    end
    local function frequency()
        local trucks = 0
        for i=1,1000 do
            roll = i
            factory.choice = nil
            produce(factory)
            assert(factory.choice == truck or factory.choice == tank)
            if factory.choice == truck then trucks = trucks + 1 end
        end
        return trucks
    end
    local selected = frequency()
    print("Dual-purpose selections per 1000 rolls", selected)
    if baseline then assert(selected == 0) return end
    assert(selected >= 249 and selected <= 250)
    for _, field in ipairs({"toairweapon","waterweapon","stockpile","interceptor","paralyzer"}) do
        weapons.rocket[field] = true
        assert(frequency() == 0, field)
        weapons.rocket[field] = false
    end
    me.metal_produced = 0
    assert(frequency() == 0)
    me.metal_produced = 5
    roles[4] = "sky"
    assert(frequency() == 0)
    roles[4], roles[3] = "support", "support"
    assert(frequency() == 0)
    roles[3], roles[4] = "front", "front"
    me.difficulty = "medium"
    assert(frequency() == 0)
    me.difficulty, air_war = "hard", true
    assert(frequency() == 0)
    air_war, more.missiles = false, false
    assert(frequency() == 0)
    print("PASS weapon exclusions, income, composition, difficulty, islands and control")
end
]], "factory decisions", "t", setmetatable({}, {__index=_G})))
run()(arg[1] ~= nil)
