# Unit portraits

Use the [approved style sheet](style.webp) for lighting, material finish and readability. The five approved portraits are unchanged. The Solar Collector draft uses a textured model posed from the Go routine in rev31.gp3. The 64 px build images come from anims/armcom1.gaf, separate from the 96 px PCX portraits. Use the GAF camera and straight cell rows. Its four hinged panels rotate 90 degrees outward over 1.5 seconds. The central pyramid stays in place. Use the fully deployed silhouette, as the unanimated mesh is closed.

![Six construction portraits in a two-column grid](batch-001.webp)

## First review queue

| Position | Verified ID | Geometry to retain | Status |
| --- | --- | --- | --- |
| Top left | ARMSOLAR | Four low trapezoidal wings around a fixed solar pyramid with a pale cap in the build icon | Draft |
| Top right | ARMWIN | Check hub, mast and blade count against the deployed pose | Approved |
| Middle left | ARMESTOR | Yellow panels and crossed roof beams | Approved |
| Middle right | ARMMSTOR | Closed roof with raised bridge and rails, no loose ingots | Approved |
| Bottom left | ARMMEX | Two end blocks and paired slanted supports | Approved |
| Bottom right | ARMMAKR | Bent outriggers and raised gold dome | Approved |

[Full review queue](queue.csv) · 272 unique definitions in 46 batches. The first six use portraits from ccdata.ccx and models from totala1.hpi. Four IDs lack matching portraits in this installation. Keep those on hold until a reference is supplied.

For textured geometry use the private TA-model-viewer.html when available. Only ARMSOLAR has script-derived motion in this viewer. The earlier private pack has an obsolete collector draft. Agents with access to the private TA-unit-references.zip can open the numbered HTML files directly. Otherwise regenerate the sheets below. Match by ID across installations, since the roster can vary.

## Make the reference sheets

From the checkout root, with Python 3.9 or later, use one of these commands. The second scans the installed roster, including units outside the build menus. Use a fresh private output folder each time.

```sh
python tools/coop/web/unit_references.py "/path/to/game" "../ta-first-six" armsolar armwin armestor armmstor armmex armmakr
python tools/coop/web/unit_references.py "/path/to/game" "../ta-roster"
```

Open batch-001.html locally. Each row shows the original PCX and two views of the static 3DO mesh. The sheets work offline. The index.json file records IDs, source paths, archive names and missing inputs. Send only the requested sheet privately to an agent without local access. Keep sheets, original pictures, game data and captures out of Git and public issues.

Loose files take priority, then GP3, CCX, UFO and HPI in alphabetical order within each extension. This is a reference scan. For mods, duplicate definitions, animated pieces, unusual poses or hidden parts, confirm the active unit in a private gameplay capture. Mesh views omit textures, animation and script visibility. The original portrait controls palette and framing. The model controls proportions and parts. Resolve contradictions before drawing.

## Art pass

1. Claim up to six IDs in the review queue with a branch or PR link. Work from the same sheet and keep its row order. Record missing inputs and skip those units.
2. Provide the artist with the relevant original, model views, and the approved style example. Use this brief.

   > Paint a square construction icon of this specific machine. Keep the original camera, silhouette, team colours, terrain and negative space. Match the model's footprint, moving parts, mounts and panel count. Use crisp machined metal, restrained wear, one upper-left light and clear contact shadows. Keep the ground quiet. No invented equipment, lettering, interface frames or badges. Prioritise recognition at 64 pixels.

3. Review three sizes. Keep a 512 px square master, check the 128 px display version and compare at 64 px beside the source. Check orientation, scale, clipping, distinct silhouettes and team colour. Inspect a crowded build menu before shipping.
4. Update this queue with the verified ID, review status and link to the approved original work. “Paired” means both references decoded. Use separate statuses for **sources checked**, **draft**, **approved** and **in game**. Only mark **in game** after checking the real build menu. Leave the existing runtime fallback in place for unreviewed units.

## Build menu replacements

The first six units have 128 × 128 RGBA assets for all three frames in the 2× art pack. The engine chooses each filename using the 64 × 64 GAF frame converted through the match palette, including alpha. Check the normal, brighter and disabled frames in a match before marking them in game.

## Offline model viewer

An agent with a checkout and access to the player's local game directory can build a self-contained HTML file using Python 3.9+ with no extra packages. From the repository root, choose a new filename outside the checkout and the game directory.

```sh
python tools/coop/web/model_viewer.py "/path/to/game" "../TA-model-viewer.html"
```

Open the generated file locally. Search by ID or name, drag to rotate and compare the pose with the portrait. The first ARM commander page uses the original GAF buttons and shows available 2× replacements beside them. Other units use PCX portraits where available.

For an agent without a browser, Node.js 22+ can export a transparent 512 px PNG from this build without installing packages. Use a new output path. The last three arguments are yaw and pitch in degrees and the solar opening percentage from 0 to 100.

```sh
node tools/coop/web/export_model.cjs "../TA-model-viewer.html" armsolar "../solar-open.png" 37 30 100
node tools/coop/web/export_model.cjs "../TA-model-viewer.html" armsolar "../solar-closed.png" 37 30 0
```

Only the solar collector reads scripted hinge angles. Wind and extractor spins are illustrative. Other models show the static hierarchy, including any hidden parts. Lighting and texture coordinates are approximate. Use a live capture to settle uncertain poses. The viewer does not execute game scripts.

The generated HTML embeds game assets. Keep it and exported PNGs private. GitHub access alone provides the source code. Agents without the archives can use a privately supplied viewer built with this version, or the specific reference images supplied by the player. Never upload the built viewer, archive contents or reference renders to public issues or branches.
