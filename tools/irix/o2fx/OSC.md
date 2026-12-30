# OSC addresses

o2fx listens on UDP port 9000 (`-l`) and sends to 192.168.0.1:9001 (`-o`),
which is the Mac when it runs under IRIS. From the Mac, send to
`127.0.0.1:9000`; IRIS needs the port forward.

Numbers may be floats or integers, of 32 or 64 bits. The control on the panel
moves to what a message sets. A slider takes 0 to 1 from one end of its
range to the other. A switch is on from 0.5 up. A control moved on the panel is
sent to the `-o` address with the same meaning.

## Controls

### Picture

| Address | Control | Value | At start |
|---|---|---|---|
| `/picture/brightness` | Brightness | 0 to 1 (0 to 1) | 1 |
| `/picture/red` | Red | 0 to 1 (0 to 1) | 1 |
| `/picture/green` | Green | 0 to 1 (0 to 1) | 1 |
| `/picture/blue` | Blue | 0 to 1 (0 to 1) | 1 |
| `/picture/mirror` | Mirror | 0 or 1 | 0 |
| `/picture/flip` | Upside down | 0 or 1 | 0 |
| `/picture/freeze` | Freeze | 0 or 1 | 0 |
| `/picture/smooth` | Smooth | 0 or 1 | 1 |
| `/picture/crop` | Crop bars | 0 or 1 | 1 |
| `/picture/swap` | Swap fields | 0 or 1 | 0 |
| `/picture/hd` | HD input | 0 or 1 | 0 |
| `/output/hd` | HD output, 1024x576 | 0 or 1 | 0 |
| `/output/window` | Show preview: the output window | 0 or 1 | 1 |
| `/output/preview` | Smooth preview: every picture in the output window | 0 or 1 | 0 |

### Effect

| Address | Control | Value | At start |
|---|---|---|---|
| `/shape/type` | Effect | 0 to 21, below | 0 |
| `/shape/view` | View (Vmesh, Amesh and City) | 0 Sway, 1 Still, 2 Fly over | 0 |
| `/shape/walls` | City walls | 0 Plain video, 1 Vivid video, 2 Lit windows | 0 |
| `/shape/pulse` | City pulse | 0 or 1 | 1 |
| `/shape/streets` | Streets: the flight through City, in place of View | 0 or 1 | 0 |
| `/shape/form` | Shape (Polyvideo) | 0 Flat, 1 Flag, 2 Bulbous, 3 Cylinder, 4 Torus, 5 Mangled torus, 6 Egg crate, 7 Wobbly, 8 Sphere, 9 Each in turn | 3 |
| `/shape/size` | Size | 0 to 1 (0.2 to 2) | 0.44 |
| `/shape/speed` | Speed | 0 to 1 (-180 to 180) | 0.62 |
| `/shape/amount` | Amount | 0 to 1 (0 to 1) | 0.5 |
| `/shape/backdrop` | Backdrop | 0 to 1 (0 to 1) | 0 |

### Trails

| Address | Control | Value | At start |
|---|---|---|---|
| `/trails/on` | Trails | 0 or 1 | 0 |
| `/trails/length` | Length | 0 to 1 (0.5 to 1) | 0.8 |
| `/trails/zoom` | Zoom | 0 to 1 (0.9 to 1.1) | 0.6 |
| `/trails/turn` | Turn | 0 to 1 (-10 to 10) | 0.55 |
| `/trails/x` | Drift across | 0 to 1 (-0.05 to 0.05) | 0.5 |
| `/trails/y` | Drift up | 0 to 1 (-0.05 to 0.05) | 0.5 |

### Finish

| Address | Control | Value | At start |
|---|---|---|---|
| `/finish/mosaic` | Mosaic | 0 to 1 (1 to 48) | 0 |
| `/finish/posterise` | Posterise | 0 to 1 (0 to 7) | 0 |
| `/finish/stutter` | Stutter | 0 to 1 (1 to 30) | 0 |
| `/finish/glow` | Glow | 0 to 1 (0 to 1) | 0 |
| `/finish/rays` | Light rays | 0 to 1 | 0 |
| `/finish/colours` | Colour drift | 0 to 1 (0 to 1) | 0 |
| `/finish/glide` | Glide | 0 to 1 (0 to 10) | 0 |
| `/finish/fade` | Fade out | 0 to 1 (0 to 1) | 0 |
| `/show/auto` | Autopilot (leaves out Chrome titles) | 0 off, or every 1 four, 2 eight, 3 sixteen, 4 thirty-two beats | 0 |
| `/show/listen` | Beat from sound | 0 or 1 | 0 |
| `/output/blackout` | Blackout | 0 or 1 | 0 |

### Effects, for `/shape/type`

| | |
|---|---|
| 0 | Full |
| 1 | Shatter |
| 2 | Cube |
| 3 | Kaleidoscope |
| 4 | Rubber |
| 5 | Particles |
| 6 | Lake |
| 7 | Aurora |
| 8 | Slit scan |
| 9 | Time block |
| 10 | Ribbons |
| 11 | Blades |
| 12 | Vmesh |
| 13 | Amesh |
| 14 | City |
| 15 | Wormhole |
| 16 | Morph |
| 17 | Chrome titles |
| 18 | Ink |
| 19 | Mirror ball |
| 20 | Chrome |
| 21 | Polyvideo |

### View

The wheels of the output window. o2fx sends them too when they are moved there.

| Address | Control | Value | Start |
|---|---|---|---|
| `/view/rotx` | Rotx | 0 to 1 (-180 to 180 degrees) | 0.5 |
| `/view/roty` | Roty | 0 to 1 (-180 to 180 degrees) | 0.5 |
| `/view/dolly` | Dolly | 0 to 1 (far to near) | 0.5 |

## Actions

| Address | Value | Effect |
|---|---|---|
| `/beat` | none, or strength 0 to 1 | a kick; 0 does nothing |
| `/title` | text, up to 40 characters | the words of Chrome titles; `\|` starts a new line. Also sent when they are typed on the panel, and on `/refresh` |
| `/mesh/levels` | up to 32 numbers, 0 to 1 | levels of sound for Amesh and City, low notes first, all in one message; they come before the sound at the audio input |
| `/mesh/level/N` | 0 to 1 | the level of band N, from 1 to 32 |
| `/rubber/poke` | X and Y, 0 to 1 each | pokes the rubber or the particles there |
| `/preset/recall` | 1 to 40 | recalls a preset; 1 to 10 are there from the start |
| `/preset/store` | 1 to 40 | stores a preset, with the name in use |
| `/preset/name` | text, up to 30 characters | names the preset in use. Also sent when one is recalled |
| `/undo` | none, or 1 | back to before the last preset, reset, store or change of the nodes |
| `/preset/original` | 1 to 40 | puts back and recalls the preset that came with o2fx; 11 to 40 become empty |
| `/refresh` | none | sends every control and the video source |

## Video source

These change the machine's video input and need an IRIS with the source
switcher.

| Address | Value | Effect |
|---|---|---|
| `/input/next` | none; 0 does nothing | the next source |
| `/input/prev` | none; 0 does nothing | the source before |
| `/input/select` | number, from 1 | that source in the list |
| `/input/name` | text | a source by name: `test_pattern`, `black`, `webcam:NAME`, `syphon:App/Server` |
| `/input/list` | none | sends one `/input/item` for each source |

The list changes as cameras and applications come and go, so `/input/name` is
the safer choice for a show. Choosing the source that is on opens it again.

o2fx sends:

| Address | Values | When |
|---|---|---|
| `/input/current` | text | the source changed through o2fx, or `/refresh` |
| `/input/item` | number, text | in answer to `/input/list` |

## Modulation

The Modulation window's controls. N counts from 1.

| Address | Value | What it does |
|---|---|---|
| `/lfo/N/rate` | 0 to 1 | how fast LFO N goes, 1 to 3: from a round in 50 seconds to 4 a second, when it is free |
| `/lfo/N/wave` | number | 0 Sine, 1 Triangle, 2 Ramp up, 3 Ramp down, 4 Square, 5 Random steps, 6 Random drift |
| `/lfo/N/lock` | number | Sync, how long once round takes: 0 Free, 1 1/4 beat, 2 1/2 beat, 3 1 beat, 4 2 beats, 5 4 beats, 6 8 beats, 7 16 beats, 8 32 beats |
| `/env/attack` | 0 to 1 | seconds a beat takes to rise |
| `/env/decay` | 0.05 to 4 | seconds it takes to die away |
| `/seq/N` | 0 to 1 | the height of step N, 1 to 8 |
| `/seq/pace` | number | Step every: 0 1/2 beat, 1 1 beat, 2 2 beats, 3 4 beats |
| `/knob/a` to `/knob/d` | 0 to 1 | the four knobs |
| `/midi/clock` | 0 or 1 | takes beats and tempo from MIDI clock |
| `/midi/channel` | number | 0 all channels, or 1 to 16 |
| `/midi/notes` | number | what notes do: 0 only modulation, 1 a beat, 2 presets, 3 effects |
| `/midi/pickup` | 0 or 1 | a knob waits until it is where its slider is |
| `/mod/N/from` | number | what moves route N, 1 to 8 (below) |
| `/mod/N/to` | number | the slider it moves (below) |
| `/mod/N/amount` | -1 to 1 | how far, as a part of the slider's length |

From: 0 Off, 1 LFO 1, 2 LFO 2, 3 LFO 3, 4 Beat, 5 Every 2nd beat, 6 Every 4th beat, 7 Every 8th beat, 8 Random, on beats, 9 Sequencer, 10 Bass, 11 Middle, 12 Treble, 13 Loudness, 14 Light in picture, 15 Motion in picture, 16 Knob A, 17 Knob B, 18 Knob C, 19 Knob D, 20 MIDI note, 21 MIDI velocity, 22 MIDI key held, 23 MIDI mod wheel, 24 MIDI pitch bend.

To: 0 Brightness, 1 Red, 2 Green, 3 Blue, 4 Size, 5 Speed, 6 Amount, 7 Backdrop, 8 Trails: length, 9 Trails: zoom, 10 Trails: turn, 11 Trails: across, 12 Trails: up, 13 Mosaic, 14 Posterise, 15 Stutter, 16 Glow, 17 Light rays, 18 Colour drift, 19 Fade out, 20 LFO 1 rate, 21 LFO 2 rate, 22 LFO 3 rate, 23 Node 1 amount, 24 Node 1 move, 25 Node 2 amount, 26 Node 2 move, 27 Node 3 amount, 28 Node 3 move, 29 Node 4 amount, 30 Node 4 move, 31 Node 5 amount, 32 Node 5 move, 33 Node 6 amount, 34 Node 6 move, 35 Node 7 amount, 36 Node 7 move, 37 Node 8 amount, 38 Node 8 move, 39 Mix level A, 40 Mix level B, 41 Mix level C, 42 Mix level D, 43 Mix level E, 44 Mix level F, 45 Mix level G, 46 Mix level H, 47 View: Rotx, 48 View: Roty, 49 View: Dolly.

## Nodes

N is 1 to 8.

| Address | Value | What it does |
|---|---|---|
| `/node/N/kind` | number | what node N does (below) |
| `/node/N/a` to `/node/N/h` | number | the pictures it takes: 0 Video, 1 From the panel, 2 Node 1, 3 Node 2, 4 Node 3, 5 Node 4, 6 Node 5, 7 Node 6, 8 Node 7, 9 Node 8, 10 Nothing. Only Mix has more than two |
| `/node/N/level/a` to `/node/N/level/h` | 0 to 1 | how much of each a Mix has |
| `/node/N/amount` | 0 to 1 | how much |
| `/node/N/move` | -1 to 1 | to the side or round |
| `/node/out` | number | the node that is shown: 0 The last in use, 1 Node 1, 2 Node 2, 3 Node 3, 4 Node 4, 5 Node 5, 6 Node 6, 7 Node 7, 8 Node 8, 9 The panel's effect alone, 10 The video, 11 Nothing |
| `/node/fine` | 0 or 1 | draws the nodes as large as the output |

Kinds: 0 Off, 1 Mix, 2 Add, 3 Multiply, 4 Screen, 5 Difference, 6 Split, 7 Negative, 8 Colour, 9 Zoom and turn, 10 Fold, 11 Feedback, 12 Blur, 13 Pulse, 14 Hold, 15 Full, 16 Shatter, 17 Cube, 18 Kaleidoscope, 19 Rubber, 20 Particles, 21 Lake, 22 Aurora, 23 Slit scan, 24 Time block, 25 Ribbons, 26 Blades, 27 Vmesh, 28 Amesh, 29 City, 30 Wormhole, 31 Morph, 32 Chrome titles, 33 Ink, 34 Mirror ball, 35 Crossfade, 36 Edges, 37 Sharpen, 38 Sketch, 39 Gradient, 40 Subtract, 41 Logical AND, 42 Equivalence, 43 Chrome, 44 Polyvideo.
