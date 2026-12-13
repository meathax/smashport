# Ultra+ on Windows

Choose **Options → Enhance → Presets → Ultra+**. Moving one step left returns to Ultra. Existing profiles and new installations keep their previous defaults. The picture filter remains a separate choice. Nearest preserves the native pixel edges.

Ultra+ uses the resident lighting pipeline. On a compatible GPU it requests hardware ray tracing, maximum bounce lighting and volumetric light. Without DXR the stage still has procedural materials, local highlights and animated lighting. The Windows player stores the choice as `ultra_plus`. Changing individual settings can produce a custom preset.

## What changes

* Actor shading uses neighbouring pixels from the same palette bank to estimate relief. Bright neutral pixels take a tighter highlight. Warm colours receive a softer edge. These material estimates can vary with palette swaps.
* The deck uses room coordinates for panel joints, rivets, brushed metal, recessed fan grilles and perimeter lamps. Damage to the lamp feed can darken a segment. The room geometry and collision map stay unchanged.
* Fresh splashes retain their colour. After 65 game ticks the stain starts to settle. At 560 ticks dry pigment is most visible in the joints. Score panels are protected from persistent deposits. The existing boot and tread marks share the wet surface.
* The light follows the observed studio aim. On an exit cue it changes to gold and foil falls behind gameplay sprites. Reduced motion suppresses foil and freezes the new moving deck lights. Reduced flashing suppresses the new boss pulse and electrical flicker.
* Mutoid, Scarface, Cobra and the finale use amber, crimson, green and violet/gold accents respectively. Explosions inject heat and outward velocity into the half-resolution smoke field. Existing blast and room lighting illuminate the smoke.

## GPU particles

Under **Options → Enhance → GPU particle budget**, choose Off, 250,000, 500,000 or 1,000,000. Ultra+ selects one million. Older Ultra+ profiles without a saved budget also start at one million. Explicit choices survive restarts. Selecting another preset turns this extra layer off. The Windows setting is `particle_budget` from 0 through 3.

The budget limits simultaneous particles. Quiet rooms can sleep. Busy rooms recycle the oldest particles in each group independently, so a shower of sparks cannot evict all the smoke. The full budget uses a 32 MB particle buffer plus render targets. Lower budgets scale down the buffer and adjust how much visual weight each particle carries.

| Particle type | Full budget | Motion and shading |
| --- | ---: | --- |
| Sparks | 150,000 | Fast streaks cool, arc and rebound from the floor and walls. |
| Blood | 150,000 | Directed sprays break into drops and settle into a wet film. |
| Fragments | 100,000 | Spinning chips tumble, bounce and cast small shadows. |
| Smoke | 250,000 | Local airflow, blast pressure and moving actors carry the haze. |
| Dust | 100,000 | Fine grains lift and drift in eddies. |
| Liquid | 200,000 | Droplets spread under surface pressure and respond to ripples. |
| Foil and embers | 50,000 | Coloured fragments flutter after impacts and during room clears. |

Particles move on game steps. Intermediate display frames shift the detail layer using velocity without advancing the simulation a second time. The renderer combines dense smoke, liquid and heat into shared pixels and draws a stable sample of fine streaks and chips. It protects sprite silhouettes and score panels and limits brightness near shots. Reduce Motion suppresses foil and softens the remaining detail. Reduce Flashing dims bright particles and their glow.

### Where the effects appear

Ultra+ enables the expanded particle effects automatically. The **Game** page still controls which pickups are available. The particle budget only affects presentation. The default Ultra preset keeps this additional simulation off.

* The 325 widescreen variants span 13 families, including 25 turrets. Their floor icons and pickup bursts use the catalogue tier, tint and recipe. Pickup silhouettes include radial stars, spinning teeth, curved rings and rising plumes. Powerful and Ultra pickups add a second moving outline. The ten standard pickup notifications also use their own colours.
* Special shots and companion fire carry short wakes. Muzzle flashes, ricochets, contacts and explosive rounds use directional fans and coloured fragments. Fire rises, frost tumbles, electricity bends sideways and heavy fragments fall faster.
* Moving boots, saws, shields, timed abilities, turret deployments, laser and lightning beams, and solar beams have separate effects. A sniper sight stays free of beam particles.
* Blasts spend part of their existing spark budget on a shaped leading edge. Hot wrecks, ground patches, frozen targets, opening gates, boss introductions and exit cues also feed the simulation.

**Tiny impact sparks** controls these coloured accents. **Prize cash bursts** controls pickup celebrations and floor glints. Weapon signatures, weapon impacts and muzzle flash settings control their corresponding effects. Reduce Motion suppresses passive movement and trails. The existing gameplay and prize settings remain independent of the graphics preset.

## Checks

Run `stv_resident_benchmark million` to fill all seven pools, check GPU counts, compare protected pixels and exercise pause, ring wrap, expiry, resets and all budget tiers. Run `stv_resident_benchmark million-4k` for a paired 4K test. It alternates the effect off and on and refills all seven pools every nine steps. Set `STV_PARTICLE_CENSUS=1` when using `stv_showcase` in `shots` mode to measure the actual population on captured frames. Only these explicit diagnostics copy the particle counters to the CPU. To isolate the simulation in matched captures, keep Ultra+ enabled and change only `particle_budget`.

Use a Windows MSVC build prepared with the selected retail L8 ZIP. Run `stv_resident_benchmark studio` for the non-DXR path, `max4k` for synthetic still and scrolling scenes, and `studio-boss-4k` for four synthetic boss workloads. The benchmark uses GPU fences. It excludes game simulation, input, audio and monitor presentation.

Run `stv_showcase particle-catalogue OUT_DIR` for a development-only visual check. It resolves the actual catalogue and floor-icon metadata, renders each isolated pickup on the same test floor and compares the final display with the particle layer off. The CSV records the GPU spark count and changed pixels for each item. The image contains 25 tiles per row in catalogue order. This check covers presentation. It does not play through every pickup in a live match.

For matched captures, build the development target `stv_showcase` and use the same input script, frame list and video settings twice. Change only `ultra_plus` between runs. Set `STV_SHOWCASE_4K=1` for 3840 × 2160 output. Compare the native frame files before evaluating the displayed images. These samples do not qualify arcade fidelity or prove a sustained frame rate.
