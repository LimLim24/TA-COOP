# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Check graphics modes through the browser room without installed archives."""
import os
import threading
import tempfile
from pathlib import Path
import base64
import json
from types import SimpleNamespace
from playwright.sync_api import sync_playwright
from server import Handler, RoomServer


def compare_graphics(page, shots, stem):
    """Capture both battlefield layers synchronously at the same simulation tick."""
    initial = page.evaluate("atlas.remastered")
    page.evaluate("atlas.setGraphics(true)")
    page.wait_for_function("el('field').dataset.detail === 'ready'", timeout=10000)
    page.evaluate("value => atlas.setGraphics(value)", initial)
    pair = page.evaluate(
        """n => {
          const original=atlas.remastered, view=atlas.view();
          const tick=()=>game.sim.settled ?? game.sim.tick;
          const report={view,tick:tick(),deviceScale:devicePixelRatio,engine:game.sim.kind};
          const image=document.createElement("canvas");
          image.width=view.width; image.height=view.height;
          const ctx=image.getContext("2d");
          try {
            for (const mode of ["classic","remastered"]) {
              atlas.setGraphics(mode==="remastered");
              ctx.clearRect(0,0,image.width,image.height);
              for(const id of ["field","pins"])
                ctx.drawImage(el(id),0,0,image.width,image.height);
              const times=[];
              for(let k=0;k<n;k++){
                const start=performance.now();
                atlas.repaint();
                times.push(performance.now()-start);
              }
              times.sort((a,b)=>a-b);
              report[mode]={png:image.toDataURL().split(",")[1],models:game.models,
                medianDrawMs:times[n>>1],p95DrawMs:times[Math.ceil(n*0.95)-1]};
              if(tick()!==report.tick || JSON.stringify(view)!==JSON.stringify(atlas.view()))
                throw Error("Changing graphics moved the camera or advanced the game");
            }
          } finally {atlas.setGraphics(original);}
          return report;
        }""",
        40,
    )
    for mode in ("classic", "remastered"):
        data = base64.b64decode(pair[mode].pop("png"))
        (shots / f"{stem}-{mode}.png").write_bytes(data)
    (shots / f"{stem}-graphics.json").write_text(json.dumps(pair, indent=2))
    return pair


def check():
    with RoomServer(("127.0.0.1", 0), Handler) as room, sync_playwright() as pw:
        origin = f"http://127.0.0.1:{room.server_port}"
        room.service = SimpleNamespace(origin=origin, solo=True, invites={}, accounts={}, music={}, cookie="local", state=lambda *_: None)
        threading.Thread(target=room.serve_forever, daemon=True).start()
        browser = pw.chromium.launch(executable_path=os.getenv("CHROMIUM"))
        page = browser.new_page(viewport={"width": 1280, "height": 900})
        errors = []
        page.on("pageerror", lambda e: errors.append(e.stack))
        page.route("**/state*", lambda route: route.fulfill(status=401, json={}))
        page.goto(origin)
        page.evaluate("TaMenu.open('options')")
        assert not page.evaluate("atlas.remastered")
        page.click('[data-action="graphics"]')
        page.click('[data-action="remastered"]')
        assert page.evaluate("atlas.remastered")
        page.keyboard.press("Escape")
        assert page.locator('[data-action="graphics"]').is_visible()
        page.reload()
        assert page.evaluate("atlas.remastered")
        # Two units sharing a placeholder should get their own model pictures.
        assets = page.evaluate("""async () => {
          const sent=[];
          unitArt.reset(message=>sent.push(message));
          unitArt.picture("alpha");
          const serial=sent[0].art.serial;
          const image=(w,h,tone)=>{
            const rgba=new Uint8ClampedArray(w*h*4);
            for(let i=0;i<rgba.length;i+=4)rgba.set([tone,tone,tone,255],i);
            rgba[3]=0;
            return {width:w,height:h,rgba,originX:4,originY:4};
          };
          const icon=image(32,32,120);
          for(const picture of ["alpha","beta","gamma"])
            unitArt.receive({serial,picture,image:picture==="gamma"?null:icon});
          for(const [model,tone] of [["a",80],["b",155]])
            unitArt.receive({serial,model,team:0,image:image(8,128,tone)});
          const a=unitArt.picture("alpha",true,"a").canvas;
          const b=unitArt.picture("beta",true,"b").canvas;
          const fallback=unitArt.picture("gamma",true,"b").canvas;
          unitArt.receive({serial,picture:"delta",image:image(32,32,165)});
          const unique=unitArt.picture("delta",true,"a").canvas;
          const plain=unitArt.picture("delta",false,"a").canvas;
          const model=unitArt.model("a",0);
          const one=unitArt.heading(model,0,1), two=unitArt.heading(model,0,2);
          const pose={poseWords:[1],root:[0,0,0]};
          const keys=[];
          for(const finish of [1,2,0]){
            unitArt.pose(10,"a",0,pose,2,0,0,finish);
            await Promise.resolve();
            const item=sent.at(-1).poses.list[0];
            keys.push(item.key);
            unitArt.receivePoses({serial,answers:[{key:item.key,image:null}]});
          }
          return [a.width,a.toDataURL()!==b.toDataURL(),fallback.width,unique.width,
            plain.width,one!==two && one.toDataURL()!==two.toDataURL(),
            one===unitArt.heading(model,0,1),one.getContext("2d").getImageData(0,0,1,1).data[3],
            new Set(keys).size];
        }""")
        assert assets == [128, True, 128, 64, 32, True, True, 0, 3], assets
        page.evaluate("""() => {
          TaMenu.close();
          document.body.append(el("viewport"));
          el("viewport").style.cssText="width:800px;height:600px";
          seat="host";
          worker={postMessage({frame}){
            if(!frame)return;
            window.lastFrame=frame;
            atlas.receive({...frame,bytes:new ArrayBuffer(frame.w*frame.h*4)});
          }};
          const p={world:{width:4000,height:4000},map:"Test",width:128,height:128,
                   scenario:{schemas:[],header:{},catalog:null}};
          game=playBattle(p,{mode:"skirmish",solo:true,host:"ARM",guest:"CORE",
                difficulty:"Hard",limit:100,fog:true,victory:"commander",resources:1000,
                engine:false,seed:1});
          const c=document.createElement("canvas");
          c.width=32; c.height=32*unitArt.HEADINGS;
          const g=c.getContext("2d");
          g.fillStyle="#00ccff";
          g.fillRect(0,0,c.width,c.height);
          const art={canvas:c,originX:16,originY:16};
          unitArt.model=()=>art;
          atlas.start(p);
          const u=game.sim.units[0];
          u.t.known=true;
          u.x=u.y=2000;
          atlas.focus(u.x,u.y);
          el("plus").click();
        }""")
        # Supply a worker frame with one contrast edge and a flat patch.
        # Verify that a round trip leaves the original bytes intact.
        result = page.evaluate("""async () => {
          const {width:w,height:h}=atlas.view();
          const bytes=new Uint8ClampedArray(w*h*4);
          for(let i=0;i<bytes.length;i+=4){
            const value=(i/4)%w<w/2?70:170;
            bytes.set([value,value,value,255],i);
          }
          const read=()=>Array.from(el("field").getContext("2d")
            .getImageData(w/2-2,10,4,1).data).filter((_,k)=>k%4===0);
          atlas.setGraphics(false);
          atlas.receive({...window.lastFrame,bytes:bytes.buffer});
          const first=read();
          atlas.setGraphics(true);
          while(el("field").dataset.detail==="pending")
            await new Promise(requestAnimationFrame);
          const enhanced=read();
          atlas.setGraphics(false);
          const restored=read();
          atlas.setGraphics(true);
          return {first,enhanced,restored};
        }""")
        assert result["first"] == result["restored"] == [70, 70, 170, 170], result
        a, b, c, d = result["enhanced"]
        assert 4 <= a - b <= 8 and 4 <= c - d <= 8 and c - b > 100, result
        probe = """() => {
          const c=el("pins"), ctx=c.getContext("2d");
          return [atlas.view(),stateChecksum(game.sim),game.models,c.width,c.height,
                  Array.from(ctx.getImageData(c.width/2,c.height/2,1,1).data)];
        }"""
        before = page.evaluate(probe)
        assert before[2] > 0 and before[3:5] == [1600, 1200], before
        assert before[5] == [0, 204, 255, 255], before
        with tempfile.TemporaryDirectory() as folder:
            pair = compare_graphics(page, Path(folder), "test")
            assert pair["classic"]["models"] == pair["remastered"]["models"] > 0
            assert (Path(folder) / "test-classic.png").read_bytes() != (
                Path(folder) / "test-remastered.png"
            ).read_bytes()
            print(pair)
        page.click("#graphics")
        classic = page.evaluate(probe)
        assert classic[:3] == before[:3] and classic[3:5] == [800, 600], classic
        assert classic[5] == before[5]
        page.click("#graphics")
        assert page.evaluate(probe) == before
        # Mimic the engine hiding a nearby enemy despite its distance.
        assert page.evaluate("""() => {
          const s=game.sim, friendly=s.units[0], visible=s.visible, kind=s.kind;
          const frame=()=>{atlas.repaint();return el("pins").toDataURL();};
          s.kind="engine";
          s.visible=u=>u===friendly;
          const enemy={...friendly,i:2,id:9999,x:2060};
          for(const enabled of [false,true]){
            atlas.setGraphics(enabled);
            const baseline=frame();
            s.units.push(enemy);
            if(frame()!==baseline)return false;
            s.units.pop();
          }
          s.kind=kind;
          s.visible=visible;
          for(let k=0;k<400;k++)
            s.units.push({...friendly,id:10000+k,x:1772+(k%20)*24,y:1829+Math.floor(k/20)*18});
          return true;
        }""")
        with tempfile.TemporaryDirectory() as folder:
            crowd = compare_graphics(page, Path(folder), "crowd")
            assert crowd["classic"]["models"] == crowd["remastered"]["models"] >= 400
            print(crowd)
        page.evaluate("""() => {
          el("viewport").style.cssText="width:3840px;height:2160px";
          el("fit").click();
        }""")
        large = page.evaluate(probe)
        assert 3000000 < large[3] * large[4] <= 8294400
        page.evaluate("localStorage.setItem('ta-coop.graphics','unexpected')")
        page.reload()
        assert not page.evaluate("atlas.remastered")
        assert not errors, errors
        browser.close()
        room.shutdown()
        print("Graphics menu, persistence, rendering, camera, checksum and 4K cap passed")


if __name__ == "__main__":
    check()
