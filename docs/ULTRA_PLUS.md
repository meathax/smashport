# Ultra+ on Windows

Choose **Options → Enhance → Presets → Ultra+**. Moving one step left returns to Ultra. Existing profiles and new installations keep their previous defaults. The picture filter remains a separate choice. Nearest preserves the native pixel edges.

Ultra+ uses the resident lighting pipeline. On a compatible GPU it requests hardware ray tracing, maximum bounce lighting and volumetric light. Without DXR the stage still has procedural materials, local highlights and animated lighting. The Windows player stores the choice as `ultra_plus`. Changing individual settings can produce a custom preset.

## What changes

* Actor shading uses neighbouring pixels from the same palette bank to estimate relief. Bright neutral pixels take a tighter highlight. Warm colours receive a softer edge. These material estimates can vary with palette swaps.
* The deck uses room coordinates for panel joints, rivets, brushed metal, recessed fan grilles and perimeter lamps. Damage to the lamp feed can darken a segment. The room geometry and collision map stay unchanged.
* Fresh splashes retain their colour. After 65 game ticks the stain starts to settle. At 560 ticks dry pigment is most visible in the joints. Score panels are protected from persistent deposits. The existing boot and tread marks share the wet surface.
* The light follows the observed studio aim. On an exit cue it changes to gold and foil falls behind gameplay sprites. Reduced motion suppresses foil and freezes the new moving deck lights. Reduced flashing suppresses the new boss pulse and electrical flicker.
* Mutoid, Scarface, Cobra and the finale use amber, crimson, green and violet/gold accents respectively. Explosions inject heat and outward velocity into the half-resolution smoke field. Existing blast and room lighting illuminate the smoke.

## Checks

Use a Windows MSVC build prepared with the selected retail L8 ZIP. Run `stv_resident_benchmark studio` for the non-DXR path, `max4k` for synthetic still and scrolling scenes, and `studio-boss-4k` for four synthetic boss workloads. The benchmark uses GPU fences. It excludes game simulation, input, audio and monitor presentation.

For matched captures, build the development target `stv_showcase` and use the same input script, frame list and video settings twice. Change only `ultra_plus` between runs. Set `STV_SHOWCASE_4K=1` for 3840 × 2160 output. Compare the native frame files before evaluating the displayed images. These samples do not qualify arcade fidelity or prove a sustained frame rate.
