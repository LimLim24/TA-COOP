-- SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
-- SPDX-License-Identifier: GPL-3.0-only

-- Run with Lua 5.4 from the repository root. Keep test hooks out of the package.
local file = assert(io.open("brains/warlord/brain.lua"))
local source, count = file:read("a"):gsub("return hooks%s*$", "")
file:close()
assert(count == 1)
local setup = [[
return function()
me = { tick=600, difficulty="hard", player=1, metal=500, metal_produced=30,
       energy=4000, energy_storage=5000, energy_produced=700 }
function me:players() return {{player=2,allied=true}} end
local contacts = {}
game = {units={}, map={world_width=8000, world_height=8000}}
function game.units:each(fn) for _, u in ipairs(contacts) do fn(u) end end
function game.build_list(t) return t.menu or {} end
weapons = {missile={range=650,guidance=true,tracks=true}, gun={range=400}, cannon={range=5000}}
base, rally, enemy_base = {x=1000,z=1000}, {x=1300,z=1000}, {x=5000,z=1000}
local function mock(id, x, record)
    local u = {id=id, owner=3, x=x, z=1000, position={x=x,z=1000}, health=100,
               alive=true, type=record, attacks=0, patrols=0}
    function u:patrol() self.patrols=self.patrols+1 self.order="patrol" self.target=nil end
    function u:head_order() return self.order end
    function u:attack(target) self.attacks=self.attacks+1 self.target=target self.order="attack" return true end
    function u:stop() self.order=nil self.target=nil end
    function u:move(p) self.order="move" self.destination=p end
    function u:queue(t) self.queued=t return true end
    function u:reaches(p) return math.abs(p.x-self.x) <= self.range end
    return u
end
local hawk = {unitname="armhawk", canfly=true, canattack=true, weapon1="missile"}
local brawl = {unitname="ARMBRAWL", canfly=true, canattack=true, weapon1="gun"}
local function fleet(n, record)
    for i=1,n do hooks.onUnitFinished(mock(i,1000,record)) end
end
local function aimed(target)
    local n=0
    for _,m in pairs(more.wing) do if m.unit.target==target then n=n+1 end end
    return n
end
contacts[1]=mock(100,5000,{unitname="factory",bmcode=0,builder=true})
contacts[2]=mock(101,2800,{unitname="mex",bmcode=0,extractsmetal=1})
local function nuclear()
    me.metal_produced, me.energy_produced = 60, 2400
    me.metal_requested, me.energy_requested = 20, 800
    me.metal, me.metal_storage, me.energy, me.energy_storage = 1600, 2000, 8000, 10000
    weapons.nuke={stockpile=true,metalpershot=2000,energypershot=180000,reloadtime=5400,areaofeffect=512}
    local reactor=mock(501,1000,{unitname="ARMFUS",bmcode=0,energymake=1000})
    local silo=mock(502,1000,{unitname="ARMSILO",bmcode=0,canattack=true,weapon1="nuke",
        buildcostmetal=3000,buildcostenergy=50000})
    silo.range=32000
    function silo:has_background_order() return self.busy==true end
    function silo:stockpile(n) self.built=(self.built or 0)+n self.busy=true return true end
    function silo:attack_ground(pt) self.aim=pt return true end
    return reactor,silo
end
local function cluster(x,record,n)
    for i=1,n do
        local u=mock(600+#contacts,x+(i%2==0 and 100 or -100),record)
        u.z=i<=2 and 924 or 1124
        contacts[#contacts+1]=u
    end
end
]]
local function test(name, body)
    local run = assert(load(source .. setup .. body .. "\nend",name,"t",setmetatable({}, {__index=_G})))
    run()()
    print("PASS",name)
end
test("basic planes park while advanced planes patrol", [[
local basic=mock(33,1000,{unitname="ARMFIG",canfly=true})
more.fly_round(basic)
assert(basic.patrols==0 and basic.order==nil)
basic.x=3000
more.fly_round(basic)
assert(basic.destination.x==1000 and basic.patrols==0)
fleet(1,hawk)
assert(more.wing[1].unit.patrols==6)
]])
test("tech path and both advanced factories", [[
for _,side in ipairs({"ARM","CORE"}) do
    hawk.unitname=side=="ARM" and "ARMHAWK" or "CORVAMP"
    brawl.unitname=side=="ARM" and "ARMBRAWL" or "CORAPE"
    local advanced={unitname=side.."ADV",bmcode=0,builder=true,menu={hawk,brawl}}
    local builder={unitname=side.."CON",canfly=true,builder=true,menu={advanced}}
    local basic={unitname=side.."T1",bmcode=0,builder=true,menu={builder}}
    local factory=mock(80,1000,basic)
    more.engineer_after=0
    produce(factory)
    assert(factory.queued==builder)
    factory.type=advanced
    produce(factory)
    assert(factory.queued==hawk)
    fleet(4,hawk)
    produce(factory)
    assert(factory.queued==brawl)
    for i=1,4 do hooks.onUnitDestroyed(more.wing[i].unit) end
end
]])
test("mass strike, retained patrol, no repeated orders and recall", [[
fleet(19,hawk)
more.fly_wing()
assert(aimed(nil)==19)
hooks.onUnitFinished(mock(20,1000,hawk))
more.fly_wing()
assert(aimed(contacts[1])==16 and aimed(nil)==4)
more.fly_wing()
assert(more.wing[20].unit.attacks==1)
contacts[3]=mock(105,1150,{unitname="enemy",canfly=true,canattack=true})
me.tick=720
more.fly_wing()
assert(aimed(contacts[3])==20 and not more.until_tick)
contacts[3].alive=false
me.tick=840
more.fly_wing()
assert(aimed(nil)==20)
]])
test("gunships raid exposed mines and avoid nearby missiles", [[
fleet(3,brawl)
more.fly_wing()
assert(aimed(contacts[2])==3)
contacts[3]=mock(99,3000,{unitname="tower",bmcode=0,canattack=true,weapon1="missile"})
me.tick=720
more.fly_wing()
assert(aimed(nil)==3)
]])
test("specialist fighter cannot attack ground", [[
weapons.missile.toairweapon=true
fleet(20,hawk)
more.fly_wing()
assert(aimed(nil)==20)
]])
test("siege focus, range, alliance, stable aim and blocked shots", [[
contacts[3]=mock(102,4900,{unitname="fusion",bmcode=0,energymake=1000})
contacts[3].owner=2
for i,name in ipairs({"ARMBRTHA","CORINT","ARMANNI","CORDOOM"}) do
    local u=mock(i,1800,{unitname=name,bmcode=0,canattack=true,weapon1="cannon",buildcostmetal=3000})
    u.range=i<=2 and 5000 or 1200
    hooks.onUnitFinished(u)
end
more.fire_batteries()
more.fire_batteries()
for i,gun in pairs(more.batteries) do
    assert(gun.unit.target==contacts[i<=2 and 1 or 2] and gun.unit.attacks==1)
end
assert(more.batteries[4].unit.target==contacts[2])
me.tick=1560
more.fire_batteries()
assert(more.batteries[1].unit.target==contacts[2] and not more.batteries[4].unit.target)
]])
test("ordinary aircraft attack in small groups without patrolling", [[
local basic={unitname="ARMTHUND",canfly=true,canattack=true,weapon1="bomb"}
weapons.bomb={dropped=true}
fleet(2,basic)
mind_planes()
assert(planes[1].attacks==0)
fleet(10,basic)
mind_planes()
local n=0
for _,p in pairs(planes) do
    n=n+p.attacks
    assert(p.patrols==0)
end
assert(n==6)
me.tick=2460
mind_planes()
for _,p in pairs(planes) do assert(p.patrols==0 and p.order=="move") end
]])
test("standard factory keeps raiding after tech and respects cap", [[
weapons.bomb={dropped=true}
local bomber={unitname="CORSHAD",canfly=true,canattack=true,weapon1="bomb",buildcostmetal=100}
local basic={unitname="CORAP",bmcode=0,builder=true,menu={bomber}}
local plant=mock(101,1000,basic)
air_plants[101]=plant
plants[102]=mock(102,1000,{unitname="CORAAP",menu={hawk}})
produce(plant)
assert(plant.queued==bomber)
plant.queued=nil
fleet(6,bomber)
produce(plant)
assert(not plant.queued)
]])
test("flying builder starts a yard and guards the completed factory", [[
local advanced={unitname="ARMAAP",bmcode=0,builder=true,menu={hawk,brawl}}
local builder=mock(31,1000,{unitname="ARMCA",canfly=true,builder=true,menu={advanced}})
function builder:guard(target) self.assist=target return true end
hooks.onUnitFinished(builder)
builder.order=nil
local placed
place_at_back=function(who,record) assert(who==builder) placed=record return true,800,800 end
more.expand_air()
assert(placed==advanced)
local factory=mock(32,800,advanced)
hooks.onUnitFinished(factory)
me.tick=3000
more.expand_air()
assert(builder.assist==factory)
]])
test("advanced strike breaks off after half the attacking force is lost", [[
fleet(20,hawk)
more.fly_wing()
for i=13,20 do hooks.onUnitDestroyed(more.wing[i].unit) end
more.fly_wing()
assert(aimed(nil)==12 and more.until_tick==nil)
]])
test("silo needs advanced menu, completed fusion, surplus and reserves", [[
local plant,silo=nuclear()
local b=mock(500,1000,{unitname="ARMACK",menu={silo.type,plant.type}})
plant.type.energystorage=2000
assert(builder_menu(b.type).energy[1]==plant.type)
assert(builder_menu(b.type).silo==silo.type)
assert(not builder_menu({unitname="ARMCK"}).silo)
place_behind=function() return true end
assert(not more.try_silo(b,silo.type))
hooks.onUnitFinished(plant)
me.metal_requested=59
assert(not more.try_silo(b,silo.type))
me.metal_requested,me.energy=20,6000
assert(not more.try_silo(b,silo.type))
me.energy=8000
assert(more.try_silo(b,silo.type) and not more.try_silo(b,silo.type))
me.tick=6000
rising={silo}
assert(not more.try_silo(b,silo.type))
rising={}
hooks.onUnitFinished(silo)
assert(not more.try_silo(b,silo.type))
hooks.onUnitDestroyed(silo)
assert(more.try_silo(b,silo.type))
hooks.onUnitDestroyed(plant)
assert(not more.has_fusion())
]])
test("density wins, then value, with allies and range checked", [[
local plant,silo=nuclear()
contacts={}
cluster(4608,{unitname="mex",bmcode=0,extractsmetal=1},4)
cluster(6656,plant.type,3)
local function aim() return more.dense_base(silo,weapons.nuke) end
local p=aim()
assert(p.x==4608 and p.z==1024 and p.count==4)
contacts[8]=mock(608,6756,plant.type)
assert(aim().x==6656)
silo.range=4000
assert(aim().x==4608)
contacts[9]=mock(609,4608,hawk)
contacts[9].owner=2
assert(not aim())
contacts[9].owner=1
assert(not aim())
]])
test("CORE queues one missile and holds it for a dense base", [[
local plant,silo=nuclear()
plant.type.unitname,silo.type.unitname="CORFUS","CORSILO"
hooks.onUnitFinished(plant)
hooks.onUnitFinished(silo)
me.energy_requested=2000
more.mind_silo()
assert(not silo.built)
me.energy_requested=800
more.mind_silo()
me.tick=me.tick+300
more.mind_silo()
assert(silo.built==1 and not silo.aim)
silo.busy=false
me.tick=me.tick+5400
cluster(4608,{unitname="wall",bmcode=0},4)
cluster(4608,hawk,4)
more.mind_silo()
assert(not silo.aim and more.silo.ready)
cluster(6656,plant.type,4)
me.tick=me.tick+300
more.mind_silo()
assert(silo.aim.x==6656 and not more.silo.ready and silo.built==1)
]])
for _,side in ipairs({"ARM","COR"}) do
test(side.." keeps the opening close and prefers vehicles", "local side='"..side.."'\n"..[[
local tank={unitname="tank",canmove=true,canattack=true,buildcostmetal=80}
local lab={unitname=side.."LAB",bmcode=0,builder=true,menu={tank},buildcostmetal=300}
local vp={unitname=side.."VP",bmcode=0,builder=true,menu={tank},buildcostmetal=600}
local solar={unitname=side.."SOLAR",bmcode=0,energymake=20}
local wind={unitname=side.."WIN",bmcode=0,energymake=50}
local mex={unitname=side.."MEX",bmcode=0,extractsmetal=1}
commander=mock(1,1000,{unitname=side.."COM",menu={lab,vp,wind,solar,mex}})
local menu=builder_menu(commander.type)
local orders={}
function commander:build(r,p)
    orders[#orders+1]={r,p.x}
    return true
end
function me:unit_count_of() return 0 end
function game.map:passable() return 1 end
function game.map:reachable() return true end
brain={random=function() return 1 end}
function brain.place(r,p,radius)
    if r==vp then
        assert(p.x==commander.x and radius==192)
        return 0,0,p.x,p.z+128
    end
    return 0,0,p.x,p.z
end
metal_under=function() return 3000 end
local function deposit(cx,m)
    return {x=cx*16+8,z=1000,cx=cx,cz=62,metal=m,retry=0}
end
spots={deposit(72,500),deposit(78,2000),deposit(92,3000)}
if side=="COR" then
    rich_start=true
    me.metal=5000
    spots[2].held=88
end
for i=1,3 do assert(open_game(commander,menu)) end
assert(orders[1][1]==solar and orders[2][1]==solar)
assert(orders[3][1]==mex and orders[3][2]==1160)
commander.x=1160
assert(open_game(commander,menu))
if side=="ARM" then
    assert(orders[4][1]==mex and orders[4][2]==1256)
    assert(open_game(commander,menu))
end
assert(orders[#orders][1]==vp and yards[1].x==1160)
assert(not open_game(commander,menu))
]])
end
