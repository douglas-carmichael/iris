/*
 * o2fx: live video effects for the O2, with a Motif panel and OSC control.
 *
 * Video comes in through the Video Library, is drawn by OpenGL in a window of
 * its own, and is controlled from the panel or by OSC messages over UDP.
 *
 *   sh build.sh
 *   ./o2fx
 *
 * Options:
 *   -l PORT        listen for OSC on this UDP port (default 9000)
 *   -o HOST:PORT   send OSC there (default 192.168.0.1:9001, the Mac)
 *   -n NODE        video source node (default: any)
 *   -H             HD input and output, 1024x576
 *   -s WxH         output size, at most 1024x1024 (default 640x480)
 *   -S             do not offer the output to IRIS as a Syphon source
 *   -m NAME        take MIDI from this port only (default: all there are)
 *   -T             print where the time goes, every 5 seconds; it slows it a little
 *   -W             offer what the screen shows of the output window, with what
 *                  lies over it, instead of the picture itself
 *
 * OSC: every control in the table below has an address. A slider takes 0 to 1
 * from one end to the other, a switch 0 or 1, the shape a number from 0.
 *   /preset/recall N, /preset/store N,
 *   /preset/original N                  N from 1 to 10
 *   /refresh                            sends the value of every control
 *   /beat [STRENGTH]                    a kick, up to 1; 0 does nothing
 *   /rubber/poke X Y                    pokes the rubber there, 0 to 1 each
 *   /show/auto N                        goes through the presets, 0 off, or
 *                                       every 4, 8, 16 or 32 beats: 1 to 4
 *   /show/listen 0 or 1                 the beat from the sound input
 *   /title TEXT                         the words of Chrome titles; | starts a line
 *   /mesh/levels L L ...                levels for Amesh, up to 32
 *   /mesh/level/N L                     one of them, N from 1
 * /picture/hd 1 takes the picture from IRIS in 1024x576 whole frames, not from
 * the video board. /finish/glide is how long a slider or a preset takes to
 * get where it is sent; shapes melt into each other over that time.
 *   /input/next                         the machine's next video source
 *   /input/prev                         and the one before
 *   /input/select N                     its source N, from 1
 *   /input/name TEXT                    the source called that in IRIS
 *   /input/list                         sends /input/item N TEXT for each
 * IRIS changes the source, for the video board too. The one that is on is
 * sent as /input/current TEXT when it changes and on /refresh.
 *   /view/rotx, /view/roty, /view/dolly the wheels of the output window
 * A drag in the output turns the effect, or with the arrow pokes the rubber.
 * Resting the pointer on a control tells what it does; Shift-F1 and a click tell more.
 * A control moved on the panel is sent; one moved by OSC is not sent back.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <bstring.h>
#include <unistd.h>
#include <errno.h>
#include <malloc.h>
#include <signal.h>
#include <math.h>
#include <ctype.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <dmedia/midi.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Intrinsic.h>
#include <X11/Shell.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <Xm/Xm.h>
#include <Xm/DrawingA.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/Label.h>
#include <Xm/MessageB.h>
#include <Xm/PushB.h>
#include <Xm/PushBG.h>
#include <Xm/RowColumn.h>
#include <Xm/Scale.h>
#include <Xm/Text.h>
#include <Xm/TextF.h>
#include <Xm/ToggleB.h>
#include <Xm/Protocols.h>
#include <Sgm/ThumbWheel.h>
#include <Sgm/Dial.h>
#include <dmedia/audio.h>
#include <dmedia/dmedia.h>
#include <dmedia/dm_params.h>
#include <dmedia/dm_image.h>
#include <dmedia/dm_buffer.h>
#include <dmedia/vl.h>
#include <GL/gl.h>
#include <GL/glu.h>
#include <GL/glx.h>

#define VERSION 48
#define MAX_WIN 1024
#define SPARE_BUFFERS 4
#define PRESETS 40
#define BANK 10                 /* of them have a button at a time */
#define NAME 30                 /* characters of a preset's name */
#define TITLE 40                /* and of a title */
#define UNDOS 12
#define PREVIEWS 10             /* how often a second the window is drawn when Syphon has the picture, unless smooth */
#define SYPHON_PORT 5797
#define PI 3.14159265358979
/* The HD input: IRIS's own service for the Mac's picture in whole frames, by
 * a system call that IRIX does not have. Anywhere else it fails. */
#define HD_W 1024
#define HD_H 576
#define HD_CALL 3001
#define HD_GRAB 1
#define HD_ROWS 2
#define OUT_ROWS 3
#define OUT_SHOW 4
#define IN_CHOOSE 5
#define IN_NAMED 6
#define IN_NAME 7
#define HD_NEED_PAGE 0x3000
#define HD_STRIP 32             /* rows at a time: as many pages, which the TLB holds */

/* ------------------------------------------------------------- controls */

enum { SLIDER, SWITCH, CHOICE };
enum { FULL, SHATTER, CUBE, KALEIDOSCOPE, RUBBER, PARTICLES, LAKE, AURORA, SLITS, BLOCK, RIBBONS, FAN,
       NET, MESH, CITY, WORMHOLE, MORPH, TITLES, INK, BALLS, CHROME, POLY, SHAPES };
static char *shape_name[SHAPES] = {
    "Full", "Shatter", "Cube", "Kaleidoscope", "Rubber", "Particles", "Lake", "Aurora", "Slit scan", "Time block",
    "Ribbons", "Blades", "Vmesh", "Amesh", "City", "Wormhole", "Morph", "Chrome titles",
    "Ink", "Mirror ball", "Chrome", "Polyvideo"
};

/* What Polyvideo lays its tiles on. The presets keep these by number. */
enum { SHEET, FLAG, BULBOUS, CYLINDER, TORUS, MANGLED, EGG_CRATE, WOBBLY, SPHERE, IN_TURN, FORMS };
static char *form_name[FORMS] = { "Flat", "Flag", "Bulbous", "Cylinder", "Torus", "Mangled torus", "Egg crate", "Wobbly", "Sphere", "Each in turn" };
enum { SWAY, STILL, OVER, VIEWS };
enum { PLAIN, VIVID, WINDOWS, WALLS };         /* what City does to the picture */
static char *view_name[VIEWS] = { "Sway", "Still", "Fly over" };
#define AUTOS   5
static char *auto_name[AUTOS] = { "Off", "Every 4 beats", "Every 8 beats", "Every 16 beats", "Every 32 beats" };
static char *walls_name[WALLS] = { "Plain video", "Vivid video", "Lit windows" };

enum {
    P_BRIGHT, P_RED, P_GREEN, P_BLUE, P_MIRROR, P_FLIP, P_FREEZE, P_SMOOTH, P_CROP, P_SWAP, P_HD, P_HD_OUT, P_SHOWN, P_PREVIEW,
    P_SHAPE, P_VIEW, P_WALLS, P_PULSE, P_STREETS, P_FORM, P_SIZE, P_SPEED, P_AMOUNT, P_BACKDROP,
    P_TRAILS, P_KEEP, P_ZOOM, P_TURN, P_SHIFT_X, P_SHIFT_Y,
    P_MOSAIC, P_POSTER, P_STUTTER, P_GLOW, P_RAYS, P_HUE, P_GLIDE, P_FADE,
    P_AUTO, P_LISTEN, P_BLACK,
    P_PANEL,                    /* those up to here are on the panel, the rest in the patch window */
    P_LFO = P_PANEL,            /* rate, wave, lock, for each */
    P_ATTACK = P_LFO + 9, P_DECAY,
    P_STEP, P_PACE = P_STEP + 8,
    P_KNOB,
    P_CLOCK = P_KNOB + 4, P_CHANNEL, P_NOTES, P_PICKUP,
    P_ROUTE,                    /* from, to, amount, for each */
    P_NODE = P_ROUTE + 24,      /* kind, A, B, amount, move, C to H, the levels of A to H, for each */
    P_OUT = P_NODE + 8 * 19, P_FINE,
    P_ROTX, P_ROTY, P_DOLLY,    /* the wheels of the output window */
    PARAMS
};
#define LFOS 3
#define STEPS_LONG 8
#define KNOBS 4
#define ROUTES 8
#define NODES 8
#define NODE_HAS 19
#define NODE_INS 8              /* of a mix; the other kinds have one or two */
#define IN_AT(i, k) (P_NODE + NODE_HAS * (i) + ((k) < 2 ? 1 : 3) + (k))
#define LEVEL_AT(i, k) (P_NODE + NODE_HAS * (i) + 11 + (k))

enum { SINE, TRIANGLE, RAMP_UP, RAMP_DOWN, SQUARE, JUMPS, DRIFT, WAVES };
static char *wave_name[WAVES] = { "Sine", "Triangle", "Ramp up", "Ramp down", "Square", "Random steps", "Random drift" };
#define LOCKS 9
static char *lock_name[LOCKS] = {
    "Free", "1/4 beat", "1/2 beat", "1 beat", "2 beats", "4 beats", "8 beats", "16 beats", "32 beats"
};
static double lock_beats[LOCKS] = { 0.0, 0.25, 0.5, 1.0, 2.0, 4.0, 8.0, 16.0, 32.0 };
#define CHANNELS 17
static char *channel_name[CHANNELS] = { "All", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15", "16" };
enum { NOTES_PATCH, NOTES_BEAT, NOTES_PRESETS, NOTES_SHAPES, NOTES };
static char *notes_name[NOTES] = { "Only modulation", "Make a beat", "Recall presets", "Pick effects" };
#define PACES 4
static char *pace_name[PACES] = { "1/2 beat", "1 beat", "2 beats", "4 beats" };
/* The presets keep these by number: new ones go at the end. */
enum { FROM_NONE, FROM_LFO, FROM_BEAT = FROM_LFO + LFOS, FROM_BEAT2, FROM_BEAT4, FROM_BEAT8, FROM_RANDOM, FROM_STEPS,
       FROM_BASS, FROM_MIDDLE, FROM_TREBLE, FROM_LOUD, FROM_LIGHT, FROM_MOTION, FROM_KNOB, FROM_NOTE = FROM_KNOB + KNOBS, FROM_VELOCITY, FROM_HELD, FROM_WHEEL, FROM_BEND, FROMS };
static char *from_name[FROMS] = {
    "Off", "LFO 1", "LFO 2", "LFO 3", "Beat", "Every 2nd beat", "Every 4th beat", "Every 8th beat", "Random, on beats", "Sequencer",
    "Bass", "Middle", "Treble", "Loudness", "Light in picture", "Motion in picture", "Knob A", "Knob B", "Knob C", "Knob D",
    "MIDI note", "MIDI velocity", "MIDI key held", "MIDI mod wheel", "MIDI pitch bend"
};
/* The nodes: small pictures made one from another, see draw_node. The presets
 * keep these by number too. */
enum { NODE_OFF, NODE_MIX, NODE_ADD, NODE_MULTIPLY, NODE_SCREEN, NODE_DIFFER, NODE_SPLIT, NODE_NEGATIVE, NODE_COLOUR, NODE_MOVE,
       NODE_FOLD, NODE_FEEDBACK, NODE_BLUR, NODE_PULSE, NODE_HOLD, NODE_SHAPE, NODE_FADE = NODE_SHAPE + CHROME,
       NODE_EDGES, NODE_SHARPEN, NODE_SKETCH, NODE_RELIEF, NODE_LESS, NODE_AND, NODE_SAME, NODE_CHROME, NODE_POLY, KINDS };
static char *kind_name[KINDS] = {
    "Off", "Mix", "Add", "Multiply", "Screen", "Difference", "Split", "Negative", "Colour", "Zoom and turn",
    "Fold", "Feedback", "Blur", "Pulse", "Hold",
    "Full", "Shatter", "Cube", "Kaleidoscope", "Rubber", "Particles", "Lake", "Aurora", "Slit scan", "Time block",
    "Ribbons", "Blades", "Vmesh", "Amesh", "City", "Wormhole", "Morph", "Chrome titles",
    "Ink", "Mirror ball", "Crossfade",
    "Edges", "Sharpen", "Sketch", "Gradient", "Subtract", "Logical AND", "Equivalence", "Chrome", "Polyvideo"
};
/* The effect that a node is, or -1: those since version 48 have numbers of their own. */
#define SHAPE_OF(kind) ((kind) >= NODE_SHAPE && (kind) < NODE_FADE ? (kind) - NODE_SHAPE : (kind) >= NODE_CHROME ? (kind) - NODE_CHROME + CHROME : -1)
enum { IN_VIDEO, IN_EFFECT, IN_NODE, IN_NONE = IN_NODE + NODES, INS };
static char *in_name[INS] = { "Video", "From the panel", "Node 1", "Node 2", "Node 3", "Node 4", "Node 5", "Node 6", "Node 7", "Node 8", "Nothing" };
enum { OUT_LAST, OUT_NODE, OUT_EFFECT = OUT_NODE + NODES, OUT_VIDEO, OUT_NONE, OUTS };
static char *out_name[OUTS] = { "The last in use", "Node 1", "Node 2", "Node 3", "Node 4", "Node 5", "Node 6", "Node 7", "Node 8", "The panel's effect alone", "The video", "Nothing" };
#define TOS 50
#define TO_LEVEL 39             /* from here on for every mix there is */
#define TO_VIEW (TO_LEVEL + NODE_INS)
#define FOR_ALL(i) ((i) >= TO_LEVEL && (i) < TO_VIEW)
static char *to_name[TOS] = {
    "Brightness", "Red", "Green", "Blue", "Size", "Speed", "Amount", "Backdrop", "Trails: length", "Trails: zoom", "Trails: turn",
    "Trails: across", "Trails: up", "Mosaic", "Posterise", "Stutter", "Glow", "Light rays", "Colour drift", "Fade out",
    "LFO 1 rate", "LFO 2 rate", "LFO 3 rate",
    "Node 1 amount", "Node 1 move", "Node 2 amount", "Node 2 move", "Node 3 amount", "Node 3 move",
    "Node 4 amount", "Node 4 move", "Node 5 amount", "Node 5 move", "Node 6 amount", "Node 6 move",
    "Node 7 amount", "Node 7 move", "Node 8 amount", "Node 8 move",
    "Mix level A", "Mix level B", "Mix level C", "Mix level D", "Mix level E", "Mix level F", "Mix level G", "Mix level H",
    "View: Rotx", "View: Roty", "View: Dolly"
};
static int to_param[TOS] = {
    P_BRIGHT, P_RED, P_GREEN, P_BLUE, P_SIZE, P_SPEED, P_AMOUNT, P_BACKDROP, P_KEEP, P_ZOOM, P_TURN,
    P_SHIFT_X, P_SHIFT_Y, P_MOSAIC, P_POSTER, P_STUTTER, P_GLOW, P_RAYS, P_HUE, P_FADE, P_LFO, P_LFO + 3, P_LFO + 6,
    P_NODE + 3, P_NODE + 4, P_NODE + NODE_HAS + 3, P_NODE + NODE_HAS + 4,
    P_NODE + 2 * NODE_HAS + 3, P_NODE + 2 * NODE_HAS + 4, P_NODE + 3 * NODE_HAS + 3, P_NODE + 3 * NODE_HAS + 4,
    P_NODE + 4 * NODE_HAS + 3, P_NODE + 4 * NODE_HAS + 4, P_NODE + 5 * NODE_HAS + 3, P_NODE + 5 * NODE_HAS + 4,
    P_NODE + 6 * NODE_HAS + 3, P_NODE + 6 * NODE_HAS + 4, P_NODE + 7 * NODE_HAS + 3, P_NODE + 7 * NODE_HAS + 4,
    LEVEL_AT(0, 0), LEVEL_AT(0, 1), LEVEL_AT(0, 2), LEVEL_AT(0, 3), LEVEL_AT(0, 4), LEVEL_AT(0, 5), LEVEL_AT(0, 6), LEVEL_AT(0, 7),
    P_ROTX, P_ROTY, P_DOLLY
};
#define LFO(N) \
    { "LFO " N, "Rate", "/lfo/" N "/rate", SLIDER, 0.0, 1.0, 0.45 }, \
    { "LFO " N, "Wave", "/lfo/" N "/wave", CHOICE, 0.0, WAVES - 1, 0.0 }, \
    { "LFO " N, "Sync", "/lfo/" N "/lock", CHOICE, 0.0, LOCKS - 1, 0.0 }
#define STEP(N) { "Sequencer", "Step " N, "/seq/" N, SLIDER, 0.0, 1.0, 0.0 }
#define KNOB(N, OSC) { "Knobs", "Knob " N, "/knob/" OSC, SLIDER, 0.0, 1.0, 0.0 }
#define ROUTE(N) \
    { "Modulation", "Route " N " from", "/mod/" N "/from", CHOICE, 0.0, FROMS - 1, 0.0 }, \
    { "Modulation", "Route " N " to", "/mod/" N "/to", CHOICE, 0.0, TOS - 1, 6.0 }, \
    { "Modulation", "Route " N " amount", "/mod/" N "/amount", SLIDER, -1.0, 1.0, 0.5 }
#define MORE(N, C, OSC) { "Nodes", "Node " N " " C, "/node/" N "/" OSC, CHOICE, 0.0, INS - 1, IN_NONE }
#define LEVEL(N, C, OSC) { "Nodes", "Node " N " level " C, "/node/" N "/level/" OSC, SLIDER, 0.0, 1.0, 1.0 }
#define NODE(N, A) \
    { "Nodes", "Node " N " kind", "/node/" N "/kind", CHOICE, 0.0, KINDS - 1, 0.0 }, \
    { "Nodes", "Node " N " A", "/node/" N "/a", CHOICE, 0.0, INS - 1, A }, \
    { "Nodes", "Node " N " B", "/node/" N "/b", CHOICE, 0.0, INS - 1, 0.0 }, \
    { "Nodes", "Node " N " amount", "/node/" N "/amount", SLIDER, 0.0, 1.0, 0.5 }, \
    { "Nodes", "Node " N " move", "/node/" N "/move", SLIDER, -1.0, 1.0, 0.0 }, \
    MORE(N, "C", "c"), MORE(N, "D", "d"), MORE(N, "E", "e"), MORE(N, "F", "f"), MORE(N, "G", "g"), MORE(N, "H", "h"), \
    LEVEL(N, "A", "a"), LEVEL(N, "B", "b"), LEVEL(N, "C", "c"), LEVEL(N, "D", "d"), \
    LEVEL(N, "E", "e"), LEVEL(N, "F", "f"), LEVEL(N, "G", "g"), LEVEL(N, "H", "h")

struct param {
    char *group, *label, *osc;
    int kind;
    float low, high, start;     /* what the effect uses; a slider goes from low to high */
    float value;                /* where it is set */
    float at;                   /* how far it has glided there */
    float use;                  /* what the picture is drawn with */
    Widget w;
    int stale;                  /* set when the panel does not show `value` yet */
};

/* The panel, the OSC addresses and the presets all come from this table. */
static struct param par[PARAMS] = {
    { "Picture", "Brightness", "/picture/brightness", SLIDER, 0.0, 1.0, 1.0 },
    { "Picture", "Red", "/picture/red", SLIDER, 0.0, 1.0, 1.0 },
    { "Picture", "Green", "/picture/green", SLIDER, 0.0, 1.0, 1.0 },
    { "Picture", "Blue", "/picture/blue", SLIDER, 0.0, 1.0, 1.0 },
    { "Picture", "Mirror", "/picture/mirror", SWITCH, 0.0, 1.0, 0.0 },
    { "Picture", "Upside down", "/picture/flip", SWITCH, 0.0, 1.0, 0.0 },
    { "Picture", "Freeze", "/picture/freeze", SWITCH, 0.0, 1.0, 0.0 },
    { "Picture", "Smooth", "/picture/smooth", SWITCH, 0.0, 1.0, 1.0 },
    { "Picture", "Crop bars", "/picture/crop", SWITCH, 0.0, 1.0, 1.0 },
    { "Picture", "Swap fields", "/picture/swap", SWITCH, 0.0, 1.0, 0.0 },
    { "Picture", "HD input", "/picture/hd", SWITCH, 0.0, 1.0, 0.0 },
    { "Picture", "HD output", "/output/hd", SWITCH, 0.0, 1.0, 0.0 },
    { "Picture", "Show preview", "/output/window", SWITCH, 0.0, 1.0, 1.0 },
    { "Picture", "Smooth preview", "/output/preview", SWITCH, 0.0, 1.0, 0.0 },
    { "Effect", "Effect", "/shape/type", CHOICE, 0.0, SHAPES - 1, 0.0 },
    { "Effect", "View", "/shape/view", CHOICE, 0.0, VIEWS - 1, 0.0 },
    { "Effect", "City walls", "/shape/walls", CHOICE, 0.0, WALLS - 1, 0.0 },
    { "Effect", "City pulse", "/shape/pulse", SWITCH, 0.0, 1.0, 1.0 },
    { "Effect", "Streets", "/shape/streets", SWITCH, 0.0, 1.0, 0.0 },
    { "Effect", "Shape", "/shape/form", CHOICE, 0.0, FORMS - 1, 3.0 },
    { "Effect", "Size", "/shape/size", SLIDER, 0.2, 2.0, 1.0 },
    { "Effect", "Speed", "/shape/speed", SLIDER, -180.0, 180.0, 45.0 },
    { "Effect", "Amount", "/shape/amount", SLIDER, 0.0, 1.0, 0.5 },
    { "Effect", "Backdrop", "/shape/backdrop", SLIDER, 0.0, 1.0, 0.0 },
    { "Trails", "Trails", "/trails/on", SWITCH, 0.0, 1.0, 0.0 },
    { "Trails", "Length", "/trails/length", SLIDER, 0.5, 1.0, 0.9 },
    { "Trails", "Zoom", "/trails/zoom", SLIDER, 0.9, 1.1, 1.02 },
    { "Trails", "Turn", "/trails/turn", SLIDER, -10.0, 10.0, 1.0 },
    { "Trails", "Drift across", "/trails/x", SLIDER, -0.05, 0.05, 0.0 },
    { "Trails", "Drift up", "/trails/y", SLIDER, -0.05, 0.05, 0.0 },
    { "Finish", "Mosaic", "/finish/mosaic", SLIDER, 1.0, 48.0, 1.0 },
    { "Finish", "Posterise", "/finish/posterise", SLIDER, 0.0, 7.0, 0.0 },
    { "Finish", "Stutter", "/finish/stutter", SLIDER, 1.0, 30.0, 1.0 },
    { "Finish", "Glow", "/finish/glow", SLIDER, 0.0, 1.0, 0.0 },
    { "Finish", "Light rays", "/finish/rays", SLIDER, 0.0, 1.0, 0.0 },
    { "Finish", "Colour drift", "/finish/colours", SLIDER, 0.0, 1.0, 0.0 },
    { "Finish", "Glide", "/finish/glide", SLIDER, 0.0, 10.0, 0.0 },
    { "Finish", "Fade out", "/finish/fade", SLIDER, 0.0, 1.0, 0.0 },
    { "Show", "Autopilot", "/show/auto", CHOICE, 0.0, AUTOS - 1, 0.0 },
    { "Show", "Beat from sound", "/show/listen", SWITCH, 0.0, 1.0, 0.0 },
    { "Show", "Blackout", "/output/blackout", SWITCH, 0.0, 1.0, 0.0 },
    LFO("1"), LFO("2"), LFO("3"),
    { "Envelope", "Attack", "/env/attack", SLIDER, 0.0, 1.0, 0.0 },
    { "Envelope", "Decay", "/env/decay", SLIDER, 0.05, 4.0, 0.5 },
    STEP("1"), STEP("2"), STEP("3"), STEP("4"), STEP("5"), STEP("6"), STEP("7"), STEP("8"),
    { "Sequencer", "Step every", "/seq/pace", CHOICE, 0.0, PACES - 1, 1.0 },
    KNOB("A", "a"), KNOB("B", "b"), KNOB("C", "c"), KNOB("D", "d"),
    { "MIDI", "MIDI clock", "/midi/clock", SWITCH, 0.0, 1.0, 1.0 },
    { "MIDI", "Channel", "/midi/channel", CHOICE, 0.0, CHANNELS - 1, 0.0 },
    { "MIDI", "Notes", "/midi/notes", CHOICE, 0.0, NOTES - 1, NOTES_BEAT },
    { "MIDI", "Pick up", "/midi/pickup", SWITCH, 0.0, 1.0, 1.0 },
    ROUTE("1"), ROUTE("2"), ROUTE("3"), ROUTE("4"), ROUTE("5"), ROUTE("6"), ROUTE("7"), ROUTE("8"),
    NODE("1", 1.0), NODE("2", 2.0), NODE("3", 3.0), NODE("4", 4.0), NODE("5", 5.0), NODE("6", 6.0), NODE("7", 7.0), NODE("8", 8.0),
    { "Nodes", "Shown", "/node/out", CHOICE, 0.0, OUTS - 1, 0.0 },
    { "Nodes", "Full size", "/node/fine", SWITCH, 0.0, 1.0, 0.0 },
    { "View", "Rotx", "/view/rotx", SLIDER, -180.0, 180.0, 0.0 },
    { "View", "Roty", "/view/roty", SLIDER, -180.0, 180.0, 0.0 },
    { "View", "Dolly", "/view/dolly", SLIDER, -1.0, 1.0, 0.0 }
};
#define SET(p) (par[p].value)
#define V(p) (par[p].use)
#define ON(p) (par[p].value >= 0.5f)

#define TURNS(p) ((p) == P_ROTX || (p) == P_ROTY)

/* An angle by its shortest way, from -180 to 180. */
static float round_off(float a)
{
    a = (float)fmod(a, 360.0);
    return a > 180.0f ? a - 360.0f : a < -180.0f ? a + 360.0f : a;
}

static float preset[PRESETS][PARAMS];
static int preset_used[PRESETS], preset_own[PRESETS];  /* own: stored by the user */
static char preset_name[PRESETS][NAME + 1], preset_title[PRESETS][TITLE + 1];
static char name_now[NAME + 1] = "";    /* of the one in use, or for the next to be stored */
static int name_stale = 1;
/* How the program is set up, which a preset leaves alone. */
#define SETUP(p) (((p) >= P_SMOOTH && (p) <= P_PREVIEW) || ((p) >= P_AUTO && (p) <= P_BLACK) || ((p) >= P_CLOCK && (p) <= P_PICKUP))

/* Which control each MIDI controller number moves, -1 for none. */
#define CCS 120                 /* those from 120 on are not controllers */
static int cc_param[CCS];
static struct { int cc, p; } cc_usual[] = {
    { 16, P_KNOB }, { 17, P_KNOB + 1 }, { 18, P_KNOB + 2 }, { 19, P_KNOB + 3 },
    { 20, P_SIZE }, { 21, P_SPEED }, { 22, P_AMOUNT }, { 23, P_BACKDROP }, { 24, P_KEEP }, { 25, P_ZOOM }, { 26, P_TURN },
    { 27, P_GLOW }, { 28, P_RAYS }, { 29, P_HUE }, { 30, P_FADE }, { 31, P_GLIDE },
    { 70, P_BRIGHT }, { 71, P_RED }, { 72, P_GREEN }, { 73, P_BLUE }, { 74, P_MOSAIC }, { 75, P_POSTER }, { 76, P_STUTTER },
    { 77, P_LFO }, { 78, P_LFO + 3 }, { 79, P_LFO + 6 }, { 80, P_TRAILS }, { 81, P_FREEZE }, { 82, P_MIRROR }, { 83, P_FLIP },
    /* The nodes: amount, move and kind of each. Their cables have none until learned. */
    { 102, P_NODE + 0 * NODE_HAS + 3 }, { 103, P_NODE + 1 * NODE_HAS + 3 }, { 104, P_NODE + 2 * NODE_HAS + 3 }, { 105, P_NODE + 3 * NODE_HAS + 3 },
    { 106, P_NODE + 4 * NODE_HAS + 3 }, { 107, P_NODE + 5 * NODE_HAS + 3 }, { 85, P_NODE + 6 * NODE_HAS + 3 }, { 86, P_NODE + 7 * NODE_HAS + 3 },
    { 108, P_NODE + 0 * NODE_HAS + 4 }, { 109, P_NODE + 1 * NODE_HAS + 4 }, { 110, P_NODE + 2 * NODE_HAS + 4 }, { 111, P_NODE + 3 * NODE_HAS + 4 },
    { 112, P_NODE + 4 * NODE_HAS + 4 }, { 113, P_NODE + 5 * NODE_HAS + 4 }, { 87, P_NODE + 6 * NODE_HAS + 4 }, { 88, P_NODE + 7 * NODE_HAS + 4 },
    { 114, P_NODE + 0 * NODE_HAS }, { 115, P_NODE + 1 * NODE_HAS }, { 116, P_NODE + 2 * NODE_HAS }, { 117, P_NODE + 3 * NODE_HAS },
    { 118, P_NODE + 4 * NODE_HAS }, { 119, P_NODE + 5 * NODE_HAS }, { 89, P_NODE + 6 * NODE_HAS }, { 90, P_NODE + 7 * NODE_HAS }
};
static int learning = 0, learn_param = -1;      /* the control that waits for a controller */
static double midi_heard = -10.0;               /* when the last MIDI clock came */
static int midi_beat = 0;                       /* the beat being given is the MIDI clock's */
static char *midi_only = NULL;
static char midi_text[80] = "";
static int midi_stale = 1;
static void open_midi(void);
static void show_monitor(void);

/* ---------------------------------------------------------------- state */

static int node = VL_ANY, win_w = 640, win_h = 480;

static VLServer svr;
static VLPath path = -1;
static VLNode src, drn;
static DMbufferpool pool;
static int vid_w, vid_h;

static XtAppContext app;
static Widget name_field = NULL, now_label, feed_menu, preset_button[BANK], setup_box = NULL, quit_box = NULL;
static int bank = 0;
static Widget midi_label = NULL, learn_button = NULL;
static Widget step_lamp[STEPS_LONG];    /* the number under each step */
static int step_now = 0;                /* the one the sequencer is on */
static Widget top, patch_box = NULL, nodes_box = NULL, tips_button, store_button, original_button, beat_button, status_area;
static Display *dpy;
static Window win;
static GLXContext ctx;
static GLuint tex_back;
static GLuint tex_glow;
static GLuint tex_rays;
static GLuint tex_half = 0;     /* the aurora, drawn at half the size */
static int half_w, half_h;
static int past_new = 0;        /* the video has a picture the past does not */
static float past_due[9];       /* 60ths of a second since each took one: a node's, or the video's */
static int have_half = 0;       /* this picture's is in there */
#define GLOW_W 128              /* the glow is made this small */
#define GLOW_H 96
static int glow_w, glow_h, back_w, back_h;

/* Video is interlaced: a picture is a field, every other line of a frame, and
 * the next one has the lines between. The newest of each kind is kept. */
static struct field {
    GLuint tex;
    int w, h;                   /* the part of the texture in use */
    int tex_w, tex_h;
    int have;
} field[3];                     /* the third is the HD input's */
#define HD 2
static int hd = 0;              /* the picture comes from there */
static int newest = 0;          /* which of them came last */
static struct field *cur;       /* the one being drawn */
static struct field node_pic;   /* or a node's picture, in the place of the video */
static int node_feed = 0;       /* the effects draw that one */
static float node_edge = 0.0f;  /* texels to keep from its edge: half of one unless it is drawn dot for dot */
static float cur_light, cur_line;       /* its share of the light; its place, in lines */

static int osc_fd = -1, listen_port = 9000, syphon = 1;
static struct sockaddr_in osc_to, syphon_to;

/* The picture is drawn out of sight, where no window can cover it, and is
 * given to IRIS from there; the window shows a copy. Without a pbuffer or
 * without IRIS it is drawn in the window. */
static int hidden = 0, by_window = 0, view_mapped = 1;
static GLXPbufferSGIX pbuf;
static GLXContext pbuf_ctx;
static GLXFBConfigSGIX pbuf_config;
static GLenum target = GL_BACK; /* the buffer it is drawn in */
static unsigned int *out_pixels;

static int last_shape = FULL;   /* the shape that melts into the present one */
static float melted = 1.0f;     /* how far it has */
static float hue = 0.0f;
static int rough = 0;           /* drawing small, for the glow */

static float beat = 0.0f;       /* the last kick, dying away */
static void next_solid(void);
static void hit_glass(float strength);
static void ink_burst(float strength);
static void ink_poke(float x, float y, float strength);
static int title_stale = 1;     /* the panel does not show the title yet */
static Widget title_field;

static void set_title(const char *text);
static char *title_now(void);
static void osc_send_text(const char *address, int n, const char *text);
static void say(const char *text);
static void ask_quit(void);
static Widget view_shell = NULL, hand_button = NULL, home_button = NULL;        /* the output window */

static int node_need[NODES + 1];                /* the last is the effect's */
static int node_order[NODES], node_count = 0;      /* what to draw, each after what it takes */
static int shown_in(void);

/* An effect is on the panel, melting away, or in a node that shows. */
/* How many pictures a kind of node takes. */
static int ins_of(int kind)
{
    return kind == NODE_MIX ? NODE_INS : (kind > NODE_MIX && kind <= NODE_SPLIT) || kind == NODE_FADE || (kind >= NODE_LESS && kind <= NODE_SAME) ? 2 : 1;
}

/* Those with a depth to look at from elsewhere. */
static int has_view(int shape)
{
    return shape != FULL && shape != KALEIDOSCOPE && shape != LAKE && shape != AURORA && shape != SLITS && shape != INK;
}

static int is_shape(int kind)
{
    return SHAPE_OF(kind) >= 0;
}

static int in_use(int shape)
{
    int i;

    if ((int)V(P_SHAPE) == shape || (melted < 1.0f && last_shape == shape)) return 1;
    for (i = 0; i < NODES; i++) if (node_need[i] && SHAPE_OF((int)SET(P_NODE + NODE_HAS * i)) == shape) return 1;
    return 0;
}

static int view_used(void)
{
    int i;

    for (i = 0; i < SHAPES; i++) if (has_view(i) && in_use(i)) return 1;
    return 0;
}

/* -T: how long each part of a picture takes. */
enum { LAP_REST, LAP_INPUT, LAP_MOVE, LAP_EFFECT, LAP_NODE, LAP_GLOW = LAP_NODE + NODES, LAP_FINISH, LAP_READ, LAP_GIVE, LAP_WINDOW, LAPS };
static char *lap_name[LAPS] = {
    "panel, OSC", "HD input", "sound, moves", "effect", "node 1", "node 2", "node 3", "node 4", "node 5", "node 6", "node 7", "node 8",
    "glow, rays", "finish", "read back", "to IRIS", "window"
};
static int timing = 0;
static void lap(int part);

/* The nodes window: where its boxes are, and whether it is to be drawn again. */
static int box_x[NODES + 3], box_y[NODES + 3], boxes_untidy = 1, board_stale = 0;
static int preset_box[PRESETS][NODES + 3][2], preset_boxes[PRESETS];

static volatile int quit = 0;

static double now(void)
{
    struct timeval tv;

    gettimeofday(&tv, NULL);
    return tv.tv_sec + tv.tv_usec * 1e-6;
}

/* What was done since the last call was this part. */
static void lap(int part)
{
    static double sum[LAPS], last = 0.0, told = 0.0;
    static int pictures = 0;
    double t, all = 0.0;
    int i;

    if (!timing) return;
    glFinish();
    t = now();
    if (last > 0.0) sum[part] += t - last;
    last = t;
    if (part != LAP_WINDOW) return;
    pictures++;
    if (told == 0.0) told = t;
    if (t - told < 5.0) return;
    for (i = 0; i < LAPS; i++) all += sum[i];
    printf("ms a picture: %.1f\n", 1000.0 * all / pictures);
    for (i = 0; i < LAPS; i++) {
        if (sum[i] / pictures > 0.00005) printf("  %-13s%6.1f\n", lap_name[i], 1000.0 * sum[i] / pictures);
        sum[i] = 0.0;
    }
    fflush(stdout);
    pictures = 0;
    told = t;
}

static void on_signal(int sig)
{
    (void)sig;
    quit = 1;
}

static void close_video(void)
{
    if (svr == NULL) return;
    if (path != -1) {
        vlEndTransfer(svr, path);
        vlDestroyPath(svr, path);
    }
    vlCloseVideo(svr);
    svr = NULL;
}

static void die(const char *what)
{
    fprintf(stderr, "o2fx: %s\n", what);
    close_video();
    exit(1);
}

static void die_vl(const char *what)
{
    fprintf(stderr, "o2fx: %s: %s\n", what, vlStrError(vlGetErrno()));
    close_video();
    exit(1);
}

static void die_dm(const char *what)
{
    int code;
    char detail[DM_MAX_ERROR_DETAIL];
    const char *msg = dmGetError(&code, detail);

    fprintf(stderr, "o2fx: %s: %s %s\n", what, msg ? msg : "unknown error", msg ? detail : "");
    close_video();
    exit(1);
}

static void check_gl(const char *where)
{
    GLenum e = glGetError();

    if (e != GL_NO_ERROR) {
        fprintf(stderr, "o2fx: GL error in %s: %s\n", where, (const char *)gluErrorString(e));
        close_video();
        exit(1);
    }
}

/* ------------------------------------------------------------------ OSC */

static int osc_pad(char *m, int n)
{
    do m[n++] = 0; while (n & 3);
    return n;
}

static void osc_send(int p)
{
    char m[128];
    int n = (int)strlen(par[p].osc);
    union { float f; unsigned int i; } u;

    if (osc_fd < 0) return;
    strcpy(m, par[p].osc);
    n = osc_pad(m, n);
    strcpy(m + n, par[p].kind == SLIDER ? ",f" : ",i");
    n = osc_pad(m, n + 2);
    if (par[p].kind == SLIDER) u.f = (SET(p) - par[p].low) / (par[p].high - par[p].low);
    else u.i = (unsigned int)(SET(p) + 0.5f);
    u.i = htonl(u.i);
    memcpy(m + n, &u, 4);
    sendto(osc_fd, m, n + 4, 0, (struct sockaddr *)&osc_to, sizeof osc_to);
}

static void send_all(void)
{
    int i;

    for (i = 0; i < PARAMS; i++) {
        /* Of a node that is not in use, only that. */
        if (i >= P_NODE && i < P_OUT && (i - P_NODE) % NODE_HAS > 0 && SET(i - (i - P_NODE) % NODE_HAS) < 0.5f) continue;
        osc_send(i);
    }
}

/* A control's new value, as the effect uses it. */
static void set_param(int p, float v)
{
    /* Written so that a NaN fails it too. */
    if (!(v >= par[p].low)) v = par[p].low;
    if (v > par[p].high) v = par[p].high;
    if (par[p].kind != SLIDER) v = (float)(int)(v + 0.5f);
    par[p].value = v;
    par[p].stale = 1;
}


static int save_presets(void);

/* What Undo goes back to: all there was before a preset, a reset or a change
 * of the nodes, or, with a slot, what was stored there. */
static struct look {
    float v[PARAMS];
    int box[NODES + 3][2], untidy, on, all, slot, used, own;
    char title[TITLE + 1], name[NAME + 1];
} looks[UNDOS];
static int look_count = 0;
static int preset_on = -1;              /* the one in use; none at first */

static int same_look(struct look *q)
{
    int i;

    if (q->slot >= 0 || strcmp(q->title, title_now()) != 0) return 0;
    for (i = 0; i < PARAMS; i++) if ((!SETUP(i) || q->all) && q->v[i] != SET(i)) return 0;
    for (i = 0; i < NODES + 3; i++) if (q->box[i][0] != box_x[i] || q->box[i][1] != box_y[i]) return 0;
    return 1;
}

static void keep_look(int slot, int all)
{
    struct look *q = &looks[0];
    int i;

    if (slot < 0 && look_count > 0 && same_look(q) && q->all == all) return;
    memmove(looks + 1, looks, (UNDOS - 1) * sizeof looks[0]);
    if (look_count < UNDOS) look_count++;
    memset(q, 0, sizeof *q);
    q->slot = slot;
    q->all = all;
    if (slot >= 0) {
        memcpy(q->v, preset[slot], sizeof q->v);
        memcpy(q->box, preset_box[slot], sizeof q->box);
        q->untidy = !preset_boxes[slot];
        q->used = preset_used[slot];
        q->own = preset_own[slot];
        strcpy(q->title, preset_title[slot]);
        strcpy(q->name, preset_name[slot]);
        return;
    }
    for (i = 0; i < PARAMS; i++) q->v[i] = SET(i);
    for (i = 0; i < NODES + 3; i++) {
        q->box[i][0] = box_x[i];
        q->box[i][1] = box_y[i];
    }
    q->untidy = boxes_untidy;
    q->on = preset_on;
    strcpy(q->title, title_now());
    strcpy(q->name, name_now);
}

static void undo(void)
{
    static struct look q;
    char text[80];
    int i;

    do {
        if (look_count == 0) {
            say("Nothing to undo");
            return;
        }
        q = looks[0];
        look_count--;
        memmove(looks, looks + 1, (UNDOS - 1) * sizeof looks[0]);
    } while (same_look(&q));
    if (q.slot >= 0) {
        memcpy(preset[q.slot], q.v, sizeof q.v);
        memcpy(preset_box[q.slot], q.box, sizeof q.box);
        preset_boxes[q.slot] = !q.untidy;
        preset_used[q.slot] = q.used;
        preset_own[q.slot] = q.own;
        strcpy(preset_title[q.slot], q.title);
        strcpy(preset_name[q.slot], q.name);
        save_presets();
        sprintf(text, "Preset %d is as it was before", q.slot + 1);
        say(text);
        return;
    }
    for (i = 0; i < PARAMS; i++) if (!SETUP(i) || (q.all && (i == P_AUTO || i == P_LISTEN))) set_param(i, q.v[i]);
    for (i = 0; i < NODES + 3; i++) {
        box_x[i] = q.box[i][0];
        box_y[i] = q.box[i][1];
    }
    boxes_untidy = q.untidy;
    board_stale = 1;
    preset_on = q.on;
    strcpy(name_now, q.name);
    name_stale = 1;
    if (strcmp(q.title, title_now()) != 0) set_title(q.title);
    send_all();
    say("Undone");
}

/* Letters that a line of the file can hold. */
static void set_name(char *to, const char *text)
{
    int n = 0;

    for (; *text && n < NAME; text++) if ((unsigned char)*text >= ' ') to[n++] = *text;
    while (n > 0 && to[n - 1] == ' ') n--;
    to[n] = 0;
}

static int uses_titles(float *v)
{
    int i;

    for (i = 0; i < NODES; i++) if ((int)v[P_NODE + NODE_HAS * i] == NODE_SHAPE + TITLES) return 1;
    return (int)v[P_SHAPE] == TITLES;
}

static void store_preset(int n)
{
    char text[80];
    int i;

    if (n < 0 || n >= PRESETS) return;
    keep_look(n, 0);
    for (i = 0; i < PARAMS; i++) preset[n][i] = SET(i);
    for (i = 0; i < NODES + 3; i++) {
        preset_box[n][i][0] = box_x[i];
        preset_box[n][i][1] = box_y[i];
    }
    preset_boxes[n] = !boxes_untidy;
    preset_used[n] = preset_own[n] = 1;
    strcpy(preset_name[n], name_now);
    strcpy(preset_title[n], title_now());
    preset_on = n;
    if (save_presets()) {
        sprintf(text, "Stored in preset %d. Undo brings back what was there", n + 1);
        say(text);
    }
}

/* The autopilot goes from preset to preset, and stays on through them. */
static float auto_beats = 0.0f;         /* since it last did */
static double auto_heard = -10.0;       /* the last beat */
static double auto_melt = -10.0;        /* when it last did */

/* As the autopilot does it: there is nothing to undo. */
static void use_preset(int n)
{
    int i;

    for (i = 0; i < PARAMS; i++)
        if (!SETUP(i)) set_param(i, preset[n][i]);
    boxes_untidy = !preset_boxes[n];
    for (i = 0; i < NODES + 3 && preset_boxes[n]; i++) {
        box_x[i] = preset_box[n][i][0];
        box_y[i] = preset_box[n][i][1];
    }
    preset_on = n;
    strcpy(name_now, preset_name[n]);
    name_stale = 1;
    if (preset_title[n][0] && uses_titles(preset[n])) set_title(preset_title[n]);
    auto_beats = 0.0f;
    send_all();
    osc_send_text("/preset/name", 0, preset_name[n]);
}

static void recall_preset(int n)
{
    char text[80];

    if (n < 0 || n >= PRESETS) return;
    if (!preset_used[n]) {
        sprintf(text, "Preset %d is empty. Tick Store, then press it, to keep what you see", n + 1);
        say(text);
        return;
    }
    keep_look(-1, 0);
    use_preset(n);
}

static void autopilot(double t, double dt)
{
    float was;
    int k, n;

    if (!ON(P_AUTO)) {
        auto_beats = 0.0f;
        return;
    }
    /* With no beats, 120 a minute. */
    if (t - auto_heard > 3.0) auto_beats += (float)(2.0 * dt);
    if (auto_beats < (float)(2 << (int)SET(P_AUTO))) return;
    for (k = 1; k < PRESETS; k++) {
        n = (preset_on + k) % PRESETS;
        /* Words are for when they are wanted. */
        if (!preset_used[n] || (int)preset[n][P_SHAPE] == TITLES) continue;
        was = SET(P_GLIDE);
        use_preset(n);
        set_param(P_GLIDE, was);      /* as slow as it was set */
        osc_send(P_GLIDE);
        auto_melt = t;
        return;
    }
}

/* Where the text at `at` ends, with its padding; -1 if it does not. */
static int osc_text(const char *m, int len, int at)
{
    while (at < len && m[at]) at++;
    if (at >= len) return -1;
    at = (at + 4) & ~3;
    return at <= len ? at : -1;
}

static void input_choose(int n);
static void input_before(void);
static void input_named(const char *name, int len);
static void input_list(void);
static void input_tell(void);
static void kick(float strength);
static void poke(float x, float y, float strength);

/* Levels of sound, low notes first, for Amesh. */
#define BANDS 32
static float band[BANDS];
static int bands = 0;           /* how many there are */
static double band_time = -10.0;        /* when one last came */
static double osc_time = -10.0;         /* and over OSC */

static void set_band(int n, float v)
{
    if (n < 0 || n >= BANDS) return;
    if (now() - band_time > 1.0) {      /* a new start */
        memset(band, 0, sizeof band);
        bands = 0;
    }
    band_time = now();
    if (n >= bands) bands = n + 1;
    band[n] = !(v > 0.0f) ? 0.0f : v > 1.0f ? 1.0f : v;         /* a NaN is 0 */
}

/* The level at x across, 0 to 1. */
static float band_at(float x)
{
    int i;

    if (bands < 2) return band[0];
    x *= bands - 1;
    i = (int)x;
    if (i > bands - 2) i = bands - 2;
    x -= i;
    return band[i] + (band[i + 1] - band[i]) * x;
}

/*
 * Amesh also listens to the machine's own sound input, through the
 * Audio Library: the last 1024 frames as a spectrum in HEARD bands, each
 * from its note to the next, as loud as it is beside the loudest of late.
 * Levels sent over OSC come first. The port is open only while it is used.
 */
#define FFT     1024
#define HEARD   24

static ALport ear = NULL;
static char *ear_name = NULL;           /* -i; none is the default input */
static double ear_used = 0.0, ear_failed = -100.0;
static float ear_rate = 44100.0f, ear_last[FFT], ear_loudest;

/* Say what sound inputs there are. */
static void ear_list(void)
{
    ALvalue v[32];
    ALpv pv[2];
    char name[64], label[64];
    int i, n = alQueryValues(AL_SYSTEM, AL_DEFAULT_INPUT, v, 32, NULL, 0);

    for (i = 0; i < n; i++) {
        name[0] = label[0] = 0;
        pv[0].param = AL_NAME;
        pv[0].value.ptr = name;
        pv[0].sizeIn = sizeof name;
        pv[1].param = AL_LABEL;
        pv[1].value.ptr = label;
        pv[1].sizeIn = sizeof label;
        if (alGetParams(v[i].i, pv, 2) >= 0) fprintf(stderr, "  %-20s %s\n", name, label);
    }
}

static void ear_open(void)
{
    ALconfig c;
    ALpv pv;
    int from = AL_DEFAULT_INPUT;
    static int said = 0;

    if (ear != NULL || now() - ear_failed < 5.0) return;
    if ((c = alNewConfig()) != NULL) {
        alSetSampFmt(c, AL_SAMPFMT_TWOSCOMP);
        alSetWidth(c, AL_SAMPLE_16);
        alSetChannels(c, AL_STEREO);
        alSetQueueSize(c, 8 * FFT);
        if (ear_name != NULL) {
            from = alGetResourceByName(AL_SYSTEM, ear_name, AL_DEVICE_TYPE);
            if (from <= 0 || alSetDevice(c, from) < 0) {
                if (!said++) {
                    fprintf(stderr, "o2fx: no sound input %s; the default is used. There are:\n", ear_name);
                    ear_list();
                }
                from = AL_DEFAULT_INPUT;
            }
        }
        ear = alOpenPort("o2fx", "r", c);
        alFreeConfig(c);
    }
    if (ear == NULL) {
        ear_failed = now();
        return;
    }
    pv.param = AL_RATE;
    if (alGetParams(from, &pv, 1) >= 0 && alFixedToDouble(pv.value.ll) >= 4000.0) ear_rate = (float)alFixedToDouble(pv.value.ll);
    memset(ear_last, 0, sizeof ear_last);
    ear_loudest = -40.0f;
}

/* Let the input go when nothing has listened for a while. */
static void ear_rest(void)
{
    if (ear == NULL || now() - ear_used < 2.0) return;
    alClosePort(ear);
    ear = NULL;
}

/* The transform of re and im, in place. */
static void transform(float *re, float *im)
{
    static float cs[FFT / 2], sn[FFT / 2];
    static int ready = 0;
    float tr, ti;
    int i, j, k, m, step;

    if (!ready) {
        for (i = 0; i < FFT / 2; i++) {
            cs[i] = (float)cos(2.0 * PI * i / FFT);
            sn[i] = (float)-sin(2.0 * PI * i / FFT);
        }
        ready = 1;
    }
    for (i = 1, j = 0; i < FFT; i++) {
        for (k = FFT >> 1; j & k; k >>= 1) j ^= k;
        j ^= k;
        if (i < j) {
            tr = re[i]; re[i] = re[j]; re[j] = tr;
            ti = im[i]; im[i] = im[j]; im[j] = ti;
        }
    }
    for (m = 1, step = FFT / 2; m < FFT; m <<= 1, step >>= 1)
        for (k = 0; k < m; k++)
            for (i = k; i < FFT; i += 2 * m) {
                j = i + m;
                tr = re[j] * cs[k * step] - im[j] * sn[k * step];
                ti = re[j] * sn[k * step] + im[j] * cs[k * step];
                re[j] = re[i] - tr;
                im[j] = im[i] - ti;
                re[i] += tr;
                im[i] += ti;
            }
}

/*
 * The beat in the sound. What is under about 110 Hz goes up at every drum and
 * bass note. How much it does is kept for the last six seconds; the distance
 * at which that repeats best is the tempo, and where the strongest of them
 * fall is the beat. The next one is then known before it comes, and notes in
 * between do no harm.
 */
#define HOP     512             /* frames to a step */
#define WAS     8               /* steps to compare, half with half */
#define UPS     640             /* that are kept */
#define FASTEST 0.33f           /* seconds from beat to beat: 182 a minute */
#define SLOWEST 0.86f           /* 70 */

static float beat_heard = 0.0f;         /* not acted on yet */
static double beat_told = -10.0;        /* when one last came from outside */
static float beat_every = 0.0f;         /* steps; 0 when there is none */

/* The tempo and the place of the beat in ups[], whose newest is at `at`. Gives
 * the steps since the last beat, or -1. */
static float find_tempo(float *ups, int at, float rate)
{
    static float line[UPS], same[UPS / 2];
    float step = HOP / rate, best = 0.0f, all = 0.0f, s, t, a, b, c, every, place = 0.0f, off;
    int i, k, low = (int)(FASTEST / step), high = (int)(SLOWEST / step) + 1, l, found = 0;

    for (s = 0.0f, i = 0; i < UPS; i++) {     /* the newest first, a little blurred */
        for (line[i] = 0.0f, k = -2; k <= 2; k++) line[i] += ups[(at - (i + k < 0 || i + k >= UPS ? i : i + k) + UPS) % UPS] * (3 - (k < 0 ? -k : k));
        s += line[i] / UPS;
    }
    for (i = 0; i < UPS; i++) {
        line[i] -= s;
        all += line[i] * line[i];
    }
    if (all <= 0.0f || high * 2 + 2 >= UPS / 2) return -1.0f;
    for (l = low - 1; l <= 2 * high + 1; l++)
        for (same[l] = 0.0f, i = 0; i < UPS - l; i++) same[l] += line[i] * line[i + l];
    for (l = low; l <= high; l++) {
        /* What repeats after one beat does after two; and most music is near
         * 125 a minute. */
        t = (float)log(l * step / 0.48f);
        a = same[2 * l - 1] > same[2 * l + 1] ? same[2 * l - 1] : same[2 * l + 1];
        s = (same[l] + 0.7f * (same[2 * l] > a ? same[2 * l] : a)) * (float)exp(-1.1f * t * t);
        if (s > best && same[l] >= same[l - 1] && same[l] >= same[l + 1]) {
            best = s;
            found = l;
        }
    }
    if (found == 0 || same[found] < 0.10f * all) return -1.0f;
    a = same[found - 1];
    b = same[found];
    c = same[found + 1];
    every = found + (a + c - 2.0f * b < 0.0f ? 0.5f * (a - c) / (a - 2.0f * b + c) : 0.0f);
    for (best = -1e30f, off = 0.0f; off < every; off += 0.5f) {
        for (s = 0.0f, t = 1.0f, k = 0; k < 9; k++, t *= 0.9f) {
            i = (int)(off + k * every + 0.5f);
            if (i + 1 < UPS) s += t * (line[i] + 0.5f * (line[i + 1] + (i > 0 ? line[i - 1] : line[i])));
        }
        if (s > best) {
            best = s;
            place = off;
        }
    }
    beat_every = every;
    return place;
}

static void find_beat(float x, float rate)
{
    static float ups[UPS], pole[3], still = 0.0f, sum = 0.0f, whole = 0.0f, was[WAS], most = 0.0f, next = 0.0f, all = 0.0f, quiet = 0.0f;
    static int n = 0, at = 0, look = 0;
    float k = 700.0f / rate, up, ago, lead = 0.045f * rate / HOP;
    int i;

    still += (x - still) * 0.1f * k;            /* what never moves */
    x -= still;
    whole += x * x;
    for (i = 0; i < 3; i++) x = pole[i] += (x - pole[i]) * k;
    sum += x * x;
    if (++n < HOP) return;
    n = 0;
    all += (whole / HOP - all) * 0.02f;
    for (i = WAS - 1; i > 0; i--) was[i] = was[i - 1];
    was[0] = sum / HOP;
    /* The last few against the few before them: two low notes at once make a
     * ripple that a shorter time would take for drums. */
    for (sum = up = 0.0f, i = 0; i < WAS / 2; i++) {
        sum += was[i] / (WAS / 2);
        up += was[i + WAS / 2] / (WAS / 2);
    }
    sum = (float)sqrt(sum);
    up = sum - (float)sqrt(up);
    quiet = sum * sum > 0.01f * all && sum > 1e-4f ? 0.0f : quiet + HOP / rate;
    if (up < 0.0f) up = 0.0f;
    if (up > most) most = up;
    most *= 0.998f;
    at = (at + 1) % UPS;
    ups[at] = most > 0.0f ? up / most : 0.0f;   /* loud or soft, it is all one */
    ups[at] *= ups[at];
    sum = whole = 0.0f;

    if (++look >= 24) {                         /* four times a second */
        look = 0;
        if ((ago = find_tempo(ups, at, rate)) < 0.0f) {
            beat_every = 0.0f;
        } else {
            ago = beat_every - ago - lead;      /* to the next, a little early */
            if (ago < 0.0f) ago += beat_every;
            /* Nearer to that, and never two for one. */
            up = ago - next;
            if (up > 0.5f * beat_every) up -= beat_every;
            if (up < -0.5f * beat_every) up += beat_every;
            next += up;
            if (next < 0.0f) next = 0.0f;
        }
    }
    if (beat_every <= 0.0f) return;
    next -= 1.0f;
    if (next > 0.0f) return;
    next += beat_every;
    if (quiet < 1.0f) beat_heard = 0.85f;
}

/* Take in what the sound input has, for the beat and for hear(). */
static int ear_new = 0;

static void ear_take(void)
{
    static short in[2 * FFT];
    int n, i, got = 0;

    ear_used = now();
    ear_open();
    if (ear == NULL) return;
    while ((n = alGetFilled(ear)) > 0) {
        if (n > FFT) n = FFT;
        if (alReadFrames(ear, in, n) < 0) return;
        memmove(ear_last, ear_last + n, (FFT - n) * sizeof(float));
        for (i = 0; i < n; i++) {
            ear_last[FFT - n + i] = (in[2 * i] + in[2 * i + 1]) / 65536.0f;
            find_beat(ear_last[FFT - n + i], ear_rate);
        }
        got += n;
        if (got >= 8 * FFT) break;      /* never held up by it */
    }
    ear_new += got;
}

static void hear(void)
{
    static float re[FFT], im[FFT], level[HEARD];
    static double before = 0.0;
    double t = now();
    float db[HEARD], top = -200.0f, lo, hi, p, most;
    int i, k;

    ear_take();
    if (ear_new == 0 || t - osc_time < 1.0) return;
    ear_new = 0;
    for (i = 0; i < FFT; i++) {
        re[i] = ear_last[i] * (0.5f - 0.5f * (float)cos(2.0 * PI * i / FFT));
        im[i] = 0.0f;
    }
    transform(re, im);
    for (k = 0; k < HEARD; k++) {
        lo = 50.0f * (float)pow(220.0, k / (double)HEARD) * FFT / ear_rate;
        hi = 50.0f * (float)pow(220.0, (k + 1) / (double)HEARD) * FFT / ear_rate;
        most = 0.0f;
        for (i = (int)(lo + 0.5f); i < (int)(hi + 0.5f) && i < FFT / 2; i++) {
            p = re[i] * re[i] + im[i] * im[i];
            if (p > most) most = p;
        }
        if (hi - lo < 1.5f) {           /* a narrow one, between two lines */
            p = 0.5f * (lo + hi);
            i = (int)p;
            p -= i;
            most = (1.0f - p) * (re[i] * re[i] + im[i] * im[i]) + p * (re[i + 1] * re[i + 1] + im[i + 1] * im[i + 1]);
        }
        /* A sine at full level is 0 dB; high notes are quieter in music, and
         * are lifted for it. */
        db[k] = 10.0f * (float)log10(most * 16.0 / ((double)FFT * FFT) + 1e-20) + 0.9f * k;
        if (db[k] > top) top = db[k];
    }
    if (t - before > 1.0) before = t;
    ear_loudest -= 4.0f * (float)(t - before);
    before = t;
    if (ear_loudest < -45.0f) ear_loudest = -45.0f;     /* hiss stays low */
    if (top > ear_loudest) ear_loudest = top;
    if (top < -65.0f) return;           /* silence: the picture shapes it */
    for (k = 0; k < HEARD; k++) {
        p = 1.0f + (db[k] - ear_loudest) / 36.0f;
        p = p < 0.0f ? 0.0f : p;
        level[k] = p > level[k] ? p : 0.75f * level[k] + 0.25f * p;
        set_band(k, level[k]);
    }
    bands = HEARD;
}

/* All levels in one message; it says how many there are. */
static void osc_levels(const char *m, int len, int types, int args)
{
    union { float f; unsigned int i; } u;
    int i;

    for (i = 0; i < BANDS && (m[types + 1 + i] == 'f' || m[types + 1 + i] == 'i'); i++) {
        if (args + 4 > len) return;
        memcpy(&u, m + args, 4);
        args += 4;
        u.i = ntohl(u.i);
        if (i == 0) band_time = -10.0;
        osc_time = now();
        set_band(i, m[types + 1 + i] == 'f' ? u.f : (float)(int)u.i);
    }
}

static void original_preset(int n);

static void name_preset(const char *text);

static void osc_message(const char *m, int len)
{
    int types, args, i, n = 0;
    float v = 1.0f;             /* a message with no value is a button */
    float two[2];
    union { float f; unsigned int i; } u;
    union { double d; long long l; unsigned long long u; } w;

    types = osc_text(m, len, 0);
    if (types < 0) return;
    if (types < len && m[types] == ',') {
        args = osc_text(m, len, types);
        if (args < 0) return;
        if (strcmp(m, "/input/name") == 0) {
            if (m[types + 1] == 's' && osc_text(m, len, args) > 0) input_named(m + args, (int)strlen(m + args));
            return;
        }
        if (strcmp(m, "/title") == 0) {
            if (m[types + 1] == 's' && osc_text(m, len, args) > 0) set_title(m + args);
            return;
        }
        if (strcmp(m, "/preset/name") == 0) {
            if (m[types + 1] == 's' && osc_text(m, len, args) > 0) name_preset(m + args);
            return;
        }
        if (strcmp(m, "/mesh/levels") == 0) {
            osc_levels(m, len, types, args);
            return;
        }
        for (i = types + 1; m[i] && n < 2; i++) {
            switch (m[i]) {
            case 'f':
            case 'i':
                if (args + 4 > len) return;
                memcpy(&u, m + args, 4);
                args += 4;
                u.i = ntohl(u.i);
                two[n++] = m[i] == 'f' ? u.f : (float)(int)u.i;
                break;
            case 'd':
            case 'h':
                if (args + 8 > len) return;
                memcpy(&u, m + args, 4);
                w.u = (unsigned long long)ntohl(u.i) << 32;
                memcpy(&u, m + args + 4, 4);
                w.u |= ntohl(u.i);
                args += 8;
                two[n++] = m[i] == 'd' ? (float)w.d : (float)w.l;
                break;
            case 'F': two[n++] = 0.0f; break;
            case 'T': case 'I': two[n++] = 1.0f; break;
            default: return;
            }
        }
        if (n > 0) v = two[0];
    }
    for (i = 0; i < PARAMS; i++) {
        if (strcmp(m, par[i].osc) == 0) {
            if (par[i].kind == SLIDER) v = par[i].low + v * (par[i].high - par[i].low);
            set_param(i, v);
            return;
        }
    }
    if (strncmp(m, "/mesh/level/", 12) == 0) {
        if (n > 0) {
            set_band(atoi(m + 12) - 1, v);
            osc_time = now();
        }
        return;
    }
    if (strcmp(m, "/refresh") == 0) {
        send_all();
        input_tell();
        osc_send_text("/title", 0, title_now());
    }
    else if (strcmp(m, "/undo") == 0) {
        if (v > 0.0f) undo();
    }
    else if (strcmp(m, "/input/list") == 0) input_list();
    else if (strcmp(m, "/input/next") == 0) {
        if (v > 0.0f) input_choose(0);      /* not as a button comes up */
    }
    else if (strcmp(m, "/input/prev") == 0) {
        if (v > 0.0f) input_before();
    }
    else if (strcmp(m, "/input/select") == 0) {
        if (v >= 1.0f && v < 1000.0f) input_choose((int)v);
    }
    else if (strcmp(m, "/beat") == 0) {
        if (v > 0.0f) beat_told = now();
        kick(v);
    }
    else if (strcmp(m, "/rubber/poke") == 0 && n == 2) poke(two[0], two[1], 1.0f);
    else if (!(v >= 1.0f && v <= PRESETS)) return;
    else if (strcmp(m, "/preset/recall") == 0) recall_preset((int)v - 1);
    else if (strcmp(m, "/preset/store") == 0) store_preset((int)v - 1);
    else if (strcmp(m, "/preset/original") == 0) {
        keep_look((int)v - 1, 0);
        original_preset((int)v - 1);
        save_presets();
        recall_preset((int)v - 1);
    }
}

/* A message, or a bundle of messages and bundles. Times are not kept: what
 * comes is done at once. */
static void osc_packet(const char *m, int len, int depth)
{
    unsigned int n;
    int at = 16;

    if (len < 16 || memcmp(m, "#bundle", 8) != 0) {
        if (len > 0 && m[0] == '/') osc_message(m, len);
        return;
    }
    if (depth > 4) return;
    while (at + 4 <= len) {
        memcpy(&n, m + at, 4);
        n = ntohl(n);
        at += 4;
        if (n > (unsigned int)(len - at)) return;
        osc_packet(m + at, (int)n, depth + 1);
        at += (int)n;
    }
}

static void read_osc(void)
{
    static char m[8192];
    struct timeval none;
    fd_set r;
    int n, i;

    if (osc_fd < 0) return;
    for (i = 0; i < 200; i++) {
        FD_ZERO(&r);
        FD_SET(osc_fd, &r);
        none.tv_sec = none.tv_usec = 0;
        if (select(osc_fd + 1, &r, NULL, NULL, &none) <= 0) return;
        n = (int)recv(osc_fd, m, sizeof m, 0);
        if (n > 0) osc_packet(m, n, 0);
    }
}

static void open_osc(const char *to)
{
    char host[128];
    const char *colon = strrchr(to, ':');
    struct hostent *h;
    struct sockaddr_in me;

    if (colon == NULL || colon == to || colon - to >= (int)sizeof host || atoi(colon + 1) < 1 || atoi(colon + 1) > 65535)
        die("-o needs HOST:PORT");
    memcpy(host, to, colon - to);
    host[colon - to] = 0;
    memset(&osc_to, 0, sizeof osc_to);
    osc_to.sin_family = AF_INET;
    osc_to.sin_port = htons((unsigned short)atoi(colon + 1));
    osc_to.sin_addr.s_addr = inet_addr(host);
    if (osc_to.sin_addr.s_addr == (unsigned int)-1) {
        h = gethostbyname(host);
        if (h == NULL) die("-o: no such host");
        memcpy(&osc_to.sin_addr, h->h_addr, 4);
    }
    syphon_to = osc_to;
    syphon_to.sin_port = htons(SYPHON_PORT);

    osc_fd = socket(AF_INET, SOCK_DGRAM, 0);
    memset(&me, 0, sizeof me);
    me.sin_family = AF_INET;
    me.sin_port = htons((unsigned short)listen_port);
    me.sin_addr.s_addr = htonl(INADDR_ANY);
    if (osc_fd < 0 || bind(osc_fd, (struct sockaddr *)&me, sizeof me) < 0) {
        perror("o2fx: no OSC");
        if (osc_fd >= 0) close(osc_fd);
        osc_fd = -1;
    }
}

/* Tell IRIS where the output is, so that it publishes it to the Mac's
 * applications as "o2fx" (it needs `syphon = true` under [graphics]). */
static void tell_syphon(int gone)
{
    static int fd = -1;
    static double last = 0;
    static char was[64];
    char place[64], msg[128];
    int x, y;
    Window child;

    if (!syphon || hidden) return;
    if (fd < 0 && (fd = socket(AF_INET, SOCK_DGRAM, 0)) < 0) return;
    if (gone) {
        sprintf(msg, "end %lu", (unsigned long)win);
    } else {
        XTranslateCoordinates(dpy, win, DefaultRootWindow(dpy), 0, 0, &x, &y, &child);
        sprintf(place, "%d %d %d %d", x, y, win_w, win_h);
        if (strcmp(place, was) == 0 && now() - last < 1.0) return;
        strcpy(was, place);
        last = now();
        sprintf(msg, "window %lu %s o2fx", (unsigned long)win, place);
    }
    sendto(fd, msg, strlen(msg), 0, (struct sockaddr *)&syphon_to, sizeof syphon_to);
}

/* -------------------------------------------------------------- presets */

/* The preset in use gets a name, or, with none, the next to be stored. */
static void name_preset(const char *text)
{
    set_name(name_now, text);
    name_stale = 1;
    if (preset_on < 0) {
        say("Now tick Store and press a number: the name goes with it");
        return;
    }
    strcpy(preset_name[preset_on], name_now);
    if (save_presets()) say("The preset has its name");
}

static char *preset_file(void)
{
    static char name[1024];
    char *home = getenv("HOME");

    sprintf(name, "%.1000s/.o2fx", home ? home : ".");
    return name;
}

static int usual_cc(int cc)
{
    int i;

    for (i = 0; i < (int)(sizeof cc_usual / sizeof cc_usual[0]); i++)
        if (cc_usual[i].cc == cc) return cc_usual[i].p;
    return -1;
}

/* A file is written beside the old one, which it takes the place of when it is
 * whole: a crash or a full disk in the middle leaves the old one. */
static FILE *new_file(char *name)
{
    static char temp[1040];
    FILE *f;

    sprintf(temp, "%s.new", name);
    f = fopen(temp, "w");
    if (f == NULL) perror(temp);
    return f;
}

static int file_done(FILE *f, char *name, int sure)
{
    char temp[1040], old[1040];
    int bad = fflush(f) != 0 || ferror(f) || (sure && fsync(fileno(f)) != 0);

    sprintf(temp, "%s.new", name);
    if (fclose(f) != 0 || bad) {
        perror(temp);
        unlink(temp);
        return 0;
    }
    if (sure) {                 /* and the one before is kept */
        sprintf(old, "%s.old", name);
        unlink(old);
        link(name, old);
    }
    if (rename(temp, name) != 0) {
        perror(name);
        return 0;
    }
    return 1;
}

/* 0 if they could not be saved. */
static int save_presets(void)
{
    FILE *f = new_file(preset_file());
    int n, i;

    if (f == NULL) {
        say("The presets could not be saved: is the disk full?");
        return 0;
    }
    fprintf(f, "nodes %d\n", NODES);
    for (n = 0; n < PRESETS; n++) {
        for (i = 0; preset_own[n] && i < PARAMS; i++)     /* the others stay with the program */
            if (!SETUP(i)) fprintf(f, "%d %s %g\n", n + 1, par[i].osc, preset[n][i]);
        if (preset_name[n][0]) fprintf(f, "name %d %s\n", n + 1, preset_name[n]);
        if (preset_own[n] && preset_title[n][0]) fprintf(f, "title %d %s\n", n + 1, preset_title[n]);
    }
    /* Where the boxes of the nodes are: "box PRESET NUMBER X Y". */
    for (n = 0; n < PRESETS; n++)
        for (i = 0; preset_own[n] && preset_boxes[n] && i < NODES + 3; i++)
            fprintf(f, "box %d %d %d %d\n", n + 1, i, preset_box[n][i][0], preset_box[n][i][1]);
    /* MIDI controllers that are not as they come: "cc NUMBER ADDRESS". */
    for (n = 0; n < CCS; n++)
        if (cc_param[n] != usual_cc(n)) fprintf(f, "cc %d %s\n", n, cc_param[n] < 0 ? "-" : par[cc_param[n]].osc);
    if (!file_done(f, preset_file(), 1)) {
        say("The presets could not be saved: is the disk full?");
        return 0;
    }
    return 1;
}

/* What o2fx looks like now is kept too, for the next start. */
static char *last_file(void)
{
    static char name[1040];

    sprintf(name, "%s.last", preset_file());
    return name;
}

static void save_last(double t, int at_once)
{
    static float was[PARAMS];
    static int on_was = -2;
    static double due = 0.0;
    FILE *f;
    int i, other = preset_on != on_was;

    for (i = 0; i < PARAMS && !other; i++) other = SET(i) != was[i];
    if (!other) return;
    if (due == 0.0) due = t + 5.0;
    if (t < due && !at_once) return;
    due = 0.0;
    for (i = 0; i < PARAMS; i++) was[i] = SET(i);
    on_was = preset_on;
    if ((f = new_file(last_file())) == NULL) return;
    for (i = 0; i < PARAMS; i++) fprintf(f, "%s %g\n", par[i].osc, SET(i));
    fprintf(f, "preset %d\ntitle %s\n", preset_on + 1, title_now());
    for (i = 0; i < NODES + 3 && !boxes_untidy; i++) fprintf(f, "box %d %d %d\n", i, box_x[i], box_y[i]);
    file_done(f, last_file(), 0);
}

/* Before version 47 Streets was one more of View. Its own line comes later. */
static float from_view(float *v)
{
    float streets = *v > 2.5f ? 1.0f : 0.0f;

    if (streets > 0.0f) *v = (float)OVER;       /* what it was to the meshes */
    return streets;
}

static void load_last(void)
{
    FILE *f = fopen(last_file(), "r");
    char line[256], osc[64];
    int i, x, y, boxes = 0;
    float v;

    if (f == NULL) return;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        if (strncmp(line, "title ", 6) == 0) set_title(line + 6);
        else if (sscanf(line, "box %d %d %d", &i, &x, &y) == 3) {
            if (i < 0 || i >= NODES + 3 || x < -1 || x > 4096 || y < 0 || y > 4096) continue;
            box_x[i] = x;
            box_y[i] = y;
            boxes++;
        } else if (sscanf(line, "%63s %f", osc, &v) == 2) {
            if (strcmp(osc, par[P_VIEW].osc) == 0) set_param(P_STREETS, from_view(&v));
            if (strcmp(osc, "preset") == 0 && v >= 0.0f && v <= PRESETS) preset_on = (int)v - 1;
            /* What would be a surprise does not come back by itself. */
            for (i = 0; i < PARAMS; i++)
                if (strcmp(osc, par[i].osc) == 0 && i != P_BLACK && i != P_FREEZE && i != P_AUTO && i != P_LISTEN) set_param(i, v);
        }
    }
    fclose(f);
    boxes_untidy = boxes != NODES + 3;
    if (preset_on >= 0 && !preset_used[preset_on]) preset_on = -1;
    if (preset_on >= 0) strcpy(name_now, preset_name[preset_on]);
}

/* What preset n is until another is stored there. */
static void original_preset(int n)
{
    static struct { int n, p; float v; } show[] = {
        { 9, P_SHAPE, BALLS }, { 9, P_GLOW, 0.35f }, { 9, P_RAYS, 0.25f }, { 9, P_AMOUNT, 0.35f },
        { 10, P_SHAPE, INK }, { 10, P_GLOW, 0.4f }, { 10, P_AMOUNT, 0.7f },
        /* Over the hills of the picture by night, in colours that change. */
        { 1, P_SHAPE, NET }, { 1, P_VIEW, OVER }, { 1, P_BACKDROP, 0.457f }, { 1, P_HUE, 0.464f },
        { 2, P_SHAPE, CITY }, { 2, P_STREETS, 1.0f }, { 2, P_WALLS, WINDOWS }, { 2, P_AMOUNT, 0.6f }, { 2, P_GLOW, 0.35f }, { 2, P_BACKDROP, 0.3f },
        { 3, P_SHAPE, WORMHOLE }, { 3, P_AMOUNT, 0.6f }, { 3, P_GLOW, 0.35f }, { 3, P_SPEED, 60.0f },
        { 4, P_SHAPE, SHATTER }, { 4, P_RAYS, 0.35f }, { 4, P_BACKDROP, 0.25f },
        { 5, P_SHAPE, MORPH }, { 5, P_BACKDROP, 0.4f }, { 5, P_GLOW, 0.3f },
        { 6, P_SHAPE, RIBBONS }, { 6, P_TRAILS, 1.0f }, { 6, P_GLOW, 0.3f },
        { 7, P_SHAPE, MESH }, { 7, P_VIEW, OVER }, { 7, P_AMOUNT, 0.6f }, { 7, P_HUE, 0.4f }, { 7, P_BACKDROP, 0.35f }, { 7, P_GLOW, 0.3f },
        { 8, P_SHAPE, TITLES }, { 8, P_RAYS, 0.8f }, { 8, P_BACKDROP, 0.3f }, { 8, P_GLOW, 0.3f }
    };
    int i;

    for (i = 0; i < PARAMS; i++) preset[n][i] = par[i].start;
    for (i = 0; i < (int)(sizeof show / sizeof show[0]); i++)
        if (show[i].n == n + 1) preset[n][show[i].p] = show[i].v;
    preset_used[n] = n < BANK;
    preset_name[n][0] = preset_title[n][0] = 0;
    preset_own[n] = preset_boxes[n] = 0;
}

/* Before version 45 there were six nodes, and Mix was what Crossfade is. */
static float from_six(int p, float v)
{
    int k = (p - P_NODE) % NODE_HAS;

    if (p == P_OUT) return v > 6.5f ? v + 2.0f : v;
    if (p < P_NODE || p > P_OUT) return v;
    if (k == 0) return v == (float)NODE_MIX ? (float)NODE_FADE : v;
    return (k == 1 || k == 2) && v > 7.5f ? (float)IN_NONE : v;
}

static void load_presets(void)
{
    int six = 1;
    FILE *f = fopen(preset_file(), "r");
    char line[256], osc[64], old[1040];
    int n, i, x, y;
    float v;

    for (n = 0; n < PRESETS; n++) original_preset(n);
    for (n = 0; n < CCS; n++) cc_param[n] = usual_cc(n);
    if (f == NULL) {            /* a crash between the two can leave that one */
        sprintf(old, "%s.old", preset_file());
        if ((f = fopen(old, "r")) == NULL) return;
    }
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        if (sscanf(line, "name %d %n", &n, &x) == 1 && n >= 1 && n <= PRESETS) {
            set_name(preset_name[n - 1], line + x);
            continue;
        }
        if (sscanf(line, "title %d %n", &n, &x) == 1 && n >= 1 && n <= PRESETS) {
            strncpy(preset_title[n - 1], line + x, TITLE);
            continue;
        }
        if (sscanf(line, "cc %d %63s", &n, osc) == 2 && n >= 0 && n < CCS) {
            cc_param[n] = -1;
            for (i = 0; i < PARAMS; i++) if (strcmp(osc, par[i].osc) == 0) cc_param[n] = i;
            continue;
        }
        if (sscanf(line, "nodes %d", &n) == 1) {
            six = n < NODES;
            continue;
        }
        if (sscanf(line, "box %d %d %d %d", &n, &i, &x, &y) == 4) {
            if (six && i >= 6) i += 2;
            if (n < 1 || n > PRESETS || i < 0 || i >= NODES + 3 || x < -1 || x > 4096 || y < 0 || y > 4096) continue;
            preset_box[n - 1][i][0] = x;
            preset_box[n - 1][i][1] = y;
            preset_boxes[n - 1] = 1;
            continue;
        }
        if (sscanf(line, "%d %63s %f", &n, osc, &v) != 3 || n < 1 || n > PRESETS) continue;
        if (strcmp(osc, par[P_VIEW].osc) == 0) preset[n - 1][P_STREETS] = from_view(&v);
        for (i = 0; i < PARAMS; i++)
            if (strcmp(osc, par[i].osc) == 0) {
                if (six) v = from_six(i, v);
                /* Before version 30 all of them were written, not only the user's. */
                if (!SETUP(i) && (n > BANK || fabs(preset[n - 1][i] - v) > 0.0001)) preset_own[n - 1] = preset_used[n - 1] = 1;
                if (!SETUP(i)) preset[n - 1][i] = v;
            }
    }
    fclose(f);
}

/* ---------------------------------------------------------------- panel */

static void midi_say(const char *text)
{
    strncpy(midi_text, text, sizeof midi_text - 1);
    midi_stale = 1;
}

/* With Learn on, the control moved last waits for a controller. */
static void learn_from(int p)
{
    char text[80];

    if (!learning) return;
    learn_param = p;
    sprintf(text, "%s, %s: now move a MIDI control", par[p].group, par[p].label);
    midi_say(text);
}

/* A control's value, while it is moved. */
static void say_value(int p)
{
    char text[120];

    sprintf(text, "%s: %.4g   (%.4g to %.4g; right-click for %.4g)", par[p].label, fabs(SET(p)) < 0.0005 * (par[p].high - par[p].low) ? 0.0 : SET(p),
            par[p].low, par[p].high, par[p].start);
    say(text);
}

static void on_slider(Widget w, XtPointer which, XtPointer call)
{
    int p = (int)((struct param *)which - par);
    XmScaleCallbackStruct *c = (XmScaleCallbackStruct *)call;

    (void)w;
    SET(p) = par[p].low + (par[p].high - par[p].low) * c->value / 1000.0f;
    learn_from(p);
    osc_send(p);
    say_value(p);
}

static void on_switch(Widget w, XtPointer which, XtPointer call)
{
    int p = (int)((struct param *)which - par);

    (void)w;
    SET(p) = ((XmToggleButtonCallbackStruct *)call)->set ? 1.0f : 0.0f;
    learn_from(p);
    osc_send(p);
}

struct pick {                   /* an entry of a menu */
    int p, i;
};

static void on_choice(Widget w, XtPointer which, XtPointer call)
{
    struct pick *k = (struct pick *)which;

    (void)w;
    (void)call;
    SET(k->p) = (float)k->i;
    learn_from(k->p);
    osc_send(k->p);
}

static void put_node(int p, float v);
static int shown_in(void);
static void on_nodes(Widget w, XtPointer which, XtPointer call);

/* The Effect menu: one of the effects by itself, or what the nodes make. */
static void on_effect(Widget w, XtPointer which, XtPointer call)
{
    struct pick *k = (struct pick *)which;
    static float out = 0.0f;
    int i, any = 0;

    keep_look(-1, 0);
    par[P_SHAPE].stale = 1;
    if (k->i < SHAPES) {
        if (shown_in() != IN_EFFECT) {
            out = SET(P_OUT);
            put_node(P_OUT, (float)OUT_EFFECT);
        }
        on_choice(w, which, call);
        return;
    }
    if (shown_in() != IN_EFFECT) return;
    for (i = 0; i < NODES; i++) any |= SET(P_NODE + NODE_HAS * i) > 0.5f;
    if (any) {
        put_node(P_OUT, (int)out == OUT_EFFECT ? (float)OUT_LAST : out);
        if (shown_in() == IN_EFFECT) put_node(P_OUT, (float)OUT_LAST);
        return;
    }
    say("There are no nodes yet: drag one into the drawing");
    on_nodes(NULL, NULL, NULL);
}

static char **choice_names(int p)
{
    if (p == P_OUT) return out_name;
    if (p >= P_NODE) return (p - P_NODE) % NODE_HAS == 0 ? kind_name : in_name;
    if (p >= P_ROUTE) return (p - P_ROUTE) % 3 == 0 ? from_name : to_name;
    if (p >= P_LFO && p < P_ATTACK) return (p - P_LFO) % 3 == 1 ? wave_name : lock_name;
    if (p == P_CHANNEL) return channel_name;
    if (p == P_NOTES) return notes_name;
    return p == P_PACE ? pace_name : p == P_VIEW ? view_name : p == P_WALLS ? walls_name : p == P_FORM ? form_name : p == P_AUTO ? auto_name : shape_name;
}

/* Back from a text to the keys that play. */
static void leave_text(void)
{
    XmProcessTraversal(beat_button, XmTRAVERSE_CURRENT);
}

static void on_title(Widget w, XtPointer which, XtPointer call)
{
    char *text = XmTextFieldGetString(w);

    (void)which;
    (void)call;
    set_title(text);
    XtFree(text);
    osc_send_text("/title", 0, title_now());
    leave_text();
}

static void on_name(Widget w, XtPointer which, XtPointer call)
{
    char *text = XmTextFieldGetString(w);

    (void)which;
    (void)call;
    name_preset(text);
    XtFree(text);
    leave_text();
}

/* ----------------------------------------------------------------- help */

static Widget help_box = NULL, help_text;

static Widget make(WidgetClass class, Widget parent, char *name, char *text);

/* What each shape is, and what Amount does to it. */
static char *shape_help[SHAPES] = {
    "the picture as it is",
    "breaks like glass on a beat; Amount: how far it flies",
    "the picture on six sides; Amount: how it tumbles",
    "mirrored wedges of the picture; Amount: how many",
    "a sheet that wobbles on a beat; Amount: how loose",
    "points that blow apart on a beat; Amount: how loose",
    "the picture over water; Amount: how rough",
    "curtains of light in its colours; Amount: how many",
    "each line from another moment; Amount: how far back",
    "two seconds as a solid block; Amount: how long",
    "bands of video that wind about; Amount: how many",
    "flat blades in its colours; Amount: how many",
    "a wire mesh as high as it is bright; Amount: how high",
    "a mesh of the sound; Amount: how high",
    "towers that follow the sound; Amount: how tall",
    "a ride down a tube, bass runs along it; Amount: how bent",
    "liquid metal, a new solid on a beat; Amount: how it runs",
    "your words in solid letters; Amount: how deep",
    "what moves stirs glowing colour; Amount: how long it lasts",
    "a mirror ball and its lights; Amount: how light the wall is",
    "a model with the picture as its skin; Amount: how it rolls",
    "tiles of video on a shape, off on a beat; Amount: how loose"
};

/* What is in preset n; returns the end of the text. */
static char *write_preset(char *t, int n)
{
    float *q;
    int i;

    q = preset[n];
    i = (int)q[P_SHAPE];
    i = i < 0 ? 0 : i >= SHAPES ? SHAPES - 1 : i;
    if (preset_name[n][0]) t += sprintf(t, "%s: ", preset_name[n]);
    t += sprintf(t, "%s", shape_name[i]);
    if (i == NET || i == MESH || i == CITY)
        t += sprintf(t, ", %s", i == CITY && q[P_STREETS] > 0.5f ? par[P_STREETS].label : view_name[q[P_VIEW] < 0.0f || q[P_VIEW] >= VIEWS ? 0 : (int)q[P_VIEW]]);
    if (i == POLY) t += sprintf(t, ", %s", form_name[q[P_FORM] < 0.0f || q[P_FORM] >= FORMS ? 0 : (int)q[P_FORM]]);
    if (i == CITY) t += sprintf(t, ", %s", walls_name[q[P_WALLS] < 0.0f || q[P_WALLS] >= WALLS ? 0 : (int)q[P_WALLS]]);
    for (i = 0; i < NODES && q[P_NODE + NODE_HAS * i] < 0.5f; i++) ;
    if (i < NODES && (int)q[P_OUT] < OUT_EFFECT) t += sprintf(t, ", Nodes");
    if (q[P_TRAILS] > 0.5f) t += sprintf(t, ", Trails");
    if (q[P_GLOW] > 0.01f) t += sprintf(t, ", Glow");
    if (q[P_RAYS] > 0.01f) t += sprintf(t, ", Light rays");
    if (q[P_HUE] > 0.01f) t += sprintf(t, ", Colour drift");
    return t;
}

/* The whole text, from what is in the presets now. */
static char *write_help(void)
{
    static char text[32768];
    char *t = text;
    int n, i;

    t += sprintf(t, "PRESETS\n\nPress a number to recall it. Tick Store first to put the picture you\nhave now there instead, or Original to get back what came with o2fx.\n\n");
    for (n = 0; n < PRESETS; n++) {
        if (!preset_used[n]) continue;
        t += sprintf(t, "  %2d  ", n + 1);
        t = write_preset(t, n);
        t += sprintf(t, "\n");
    }
    t += sprintf(t, "\nThe others of the %d are empty. < and > show ten more of them. Type a name and\n"
                    "press Return to name the one in use.\n", PRESETS);
    t += sprintf(t, "\nKEYS\n\n"
                    "  1 to 9, 0   the ten presets that have buttons now\n"
                    "  [ and ]     ten others\n"
                    "  Space       a beat\n"
                    "  B           blackout, on and off\n"
                    "  F           freeze, on and off\n"
                    "  Z or U      undo\n"
                    "  Escape      from a text back to these keys\n\n"
                    "They work in the output window too. The right button on a slider puts it\n"
                    "back to its start.\n");
    t += sprintf(t, "\nAUTOPILOT\n\nGoes from preset to preset every so many beats, or at 120 a minute when\n"
                    "there are none. It leaves out Chrome titles. Glide sets how slowly it changes.\n"
                    "\nBEATS\n\nWith Beat from sound on, the beat is found in the music at the sound input.\n"
                    "It takes some six seconds of it. Beats over OSC or from the Beat button\n"
                    "come first. In IRIS, pick the sound input in the Mac toolbar.\n"
                    "Every effect answers a beat in its own way.\n"
                    "\nMIDI\n\n"
                    "Start a MIDI port in IRIX with startmidi before o2fx, or press Find MIDI in the\n"
                    "Modulation window after it. MIDI clock gives beats and tempo, before the sound does.\n"
                    "Program change 1 to 40 recalls a preset. Notes, the mod wheel and pitch bend are\n"
                    "sources in Modulation, and Notes there gives notes something else to do.\n"
                    "To put a control on a MIDI knob: tick Learn, move the control here, then the knob.\n"
                    "Monitor there shows what comes in and what it moves.\n"
                    "\nEFFECTS\n\n");
    for (i = 0; i < SHAPES; i++) t += sprintf(t, "  %-20s%s\n", shape_name[i], shape_help[i]);
    t += sprintf(t, "\nCONTROLS\n\n"
                    "  View          Vmesh, Amesh, City: where they are seen from.\n"
                    "  Shape         what Polyvideo lays the video on\n"
                    "  Streets       flies between the towers; it is there while City is in use\n"
                    "  City walls    what is done to the video on the towers\n"
                    "  Speed         below the middle it goes backwards\n"
                    "  Backdrop      a sky behind the shape\n"
                    "  Light rays    from the brightest places; try a third\n"
                    "  Glide         how slowly sliders, presets and shapes change\n"
                    "  Beat          a kick for all that moves\n"
                    "  Modulation    LFOs, beats, a sequencer and the sound move the sliders\n"
                    "  Nodes         pictures made one from another: mixes, feedback, two effects\n"
                    "  Input         the next video source\n"
                    "  Title         words for Chrome titles; | starts a new line\n"
                    "\nVIEW\n\nThe wheels of the output window turn every effect that has a depth, and\n"
                    "go nearer. With the hand, drag in the picture; let go while it moves and it\n"
                    "goes on turning. The house brings it back. With the arrow, a drag stirs\n"
                    "Rubber, Particles and Ink. In Modulation, a Ramp up LFO to View: Roty turns it for good.\n"
                    "\nIMAGE PROCESSING\n\nIn the nodes, after the O2's own demo of it: Edges, Sharpen, Sketch, Gradient,\n"
                    "Subtract, Logical AND and Equivalence, with Negative, Blur and Add. The last\n"
                    "three of the new ones take a picture and itself a moment ago while B is empty,\n"
                    "or with Move all the way right, its first shot.\n"
                    "\nRest the pointer on a control for a tip; Tips turns them off. For more,\n"
                    "press Shift-F1 and click on anything in the panel. Escape gives up.\n");
    t += sprintf(t, "\nMIDI CONTROLLERS\n\n");
    for (i = 0; i < CCS; i++)
        if (cc_param[i] >= 0) t += sprintf(t, "  %3d  %s, %s\n", i, par[cc_param[i]].group, par[cc_param[i]].label);
    t += sprintf(t, "\nOSC, to UDP port %d\n\n"
                    "  /beat                 a beat\n"
                    "  /preset/recall N      1 to %d\n"
                    "  /preset/store N\n"
                    "  /preset/original N\n"
                    "  /preset/name TEXT     names the one in use\n"
                    "  /undo\n"
                    "  /show/auto N          autopilot: 0 off, 1 to 4\n"
                    "  /shape/type N         an effect, from 0 in the order above\n"
                    "  /title TEXT\n"
                    "  /refresh              sends back every control\n"
                    "\nEvery control has an address:\n\n", listen_port, PRESETS);
    for (i = 0; i < PARAMS; i++) t += sprintf(t, "  %-22s%s\n", par[i].osc, par[i].label);
    return text;
}

static void on_help_close(Widget w, XtPointer which, XtPointer call)
{
    (void)w;
    (void)which;
    (void)call;
    XtUnmanageChild(help_box);
}

static void on_help(Widget w, XtPointer which, XtPointer call)
{
    Arg a[8];
    Widget b;

    (void)w;
    (void)which;
    (void)call;
    if (help_box == NULL) {
        help_box = XmCreateFormDialog(top, "help", NULL, 0);
        XtVaSetValues(help_box, XmNautoUnmanage, False, XmNhorizontalSpacing, 6, XmNverticalSpacing, 6, NULL);
        XtVaSetValues(XtParent(help_box), XmNtitle, "o2fx help", XmNdeleteResponse, XmUNMAP, NULL);
        b = make(xmPushButtonWidgetClass, help_box, "close", "Close");
        XtVaSetValues(b, XmNrightAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, NULL);
        XtAddCallback(b, XmNactivateCallback, on_help_close, NULL);
        XtSetArg(a[0], XmNeditMode, XmMULTI_LINE_EDIT);
        XtSetArg(a[1], XmNeditable, False);
        XtSetArg(a[2], XmNcursorPositionVisible, False);
        XtSetArg(a[3], XmNrows, 32);
        XtSetArg(a[4], XmNcolumns, 80);
        help_text = XmCreateScrolledText(help_box, "helptext", a, 5);
        XtVaSetValues(XtParent(help_text), XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM,
                      XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, b, NULL);
        XtManageChild(help_text);
    }
    XmTextSetString(help_text, write_help());
    XtManageChild(help_box);
    XMapRaised(dpy, XtWindow(XtParent(help_box)));
}

/* ----------------------------------------------------------------- tips */

/* Resting the pointer on a control shows what it does, as Quick Help does in
 * SGI's own programs and at about its pace. Shift-F1 turns the pointer into a
 * question mark, and a click then tells more: Click for Help in the Indigo
 * Magic guidelines. Neither holds up the picture. */
#define TELLS 100
#define TIP_WAIT 0.8            /* s at rest before a tip */
#define TIP_NEXT 0.1            /* the same, coming from one that had a tip */
#define TIP_STAY 3.0            /* at least; long ones stay longer */

struct told {
    Widget w;
    char *name, *text, *osc;
    int preset, group;          /* a preset's number, or -1; for clicks only */
};

static struct told told[TELLS];
static int tolds = 0;
static Widget tip_shell = NULL, tip_label, tell_box = NULL;
static int tip_spent = 0;       /* none until the pointer goes elsewhere */
static int asking = 0;          /* 1 the next click asks, 2 it is down */
static int asked_x, asked_y;
static Widget asked_in;

#define LFO_HELP \
    "How fast it goes when it is free: from one round\nin 50 seconds to four a second.", \
    "How it moves: round, straight, in jumps or by chance.", \
    "Free: at its rate. The others: once in so many beats, in step\nwith them, or at the last tempo when none come."
#define STEP_HELP "How high the sequencer is at this step."
#define KNOB_HELP "A knob of your own: route it to several sliders to move them\ntogether, from here or over OSC."
#define ROUTE_HELP \
    "What moves the slider. Off leaves it alone.", \
    "The slider that is moved, round where it is set.", \
    "How far it is moved. To the left of the middle\nit goes the other way; in the middle not at all."

/* Those of the nodes are drawn, and have no tips. */
static char *param_help[] = {
    "How light the picture is.",
    "How much red there is in the picture.",
    "How much green there is in the picture.",
    "How much blue there is in the picture.",
    "Swaps left and right.",
    "Turns the picture over.",
    "Holds the picture. The effect goes on moving.",
    "Makes one picture of the two fields of video, so that\nedges do not flicker. HD input does not need it.",
    "Cuts off the black bars at the edges of the video.\nHD input has none.",
    "Try this if what moves shakes from side to side.\nHD input does not need it.",
    "Takes whole pictures of 1024x576 from IRIS instead of\nthe video board. The effect looks sharper but may run slower.",
    "Makes the output 1024x576, a wide screen, or puts it back\nas it was. Presets leave this alone. It may run slower.",
    "Shows the output window. Hidden, all of it runs faster.\nSyphon gets every picture either way.",
    "Draws the output window for every picture, not ten times\na second. It looks better here, but all of it runs slower.\nSyphon gets every picture either way.",
    "One effect, or Nodes for the picture that they make.\nHelp has a line on each.",
    "Where the effect is seen from.\nUsed by Vmesh, Amesh and City, unless Streets is on.",
    "What is done to the video on the towers.\nUsed by City.",
    "The whole city goes dark between beats and flares on each.\nUsed by City.",
    "Flies through City between the towers, near the ground\nand round the corners. It is here while City is in use.",
    "What the video is laid on, in tiles. Each in turn goes to\nanother every 4 beats. Used by Polyvideo.",
    "How large the effect is, or how wide the view\nwhen it flies through something.",
    "How fast the effect moves. In the middle it stands still,\nto the left it goes backwards. Some, such as Ink, do not use it.",
    NULL,
    "The video as a dim sky behind the effect.",
    "Leaves the last pictures standing behind what moves.",
    "How long trails last. Needs Trails.",
    "Trails grow outwards to the right of the middle,\nand shrink to the left. Needs Trails.",
    "Turns the trails. Needs Trails.",
    "Trails drift left or right. Needs Trails.",
    "Trails drift down or up. Needs Trails.",
    "Breaks the picture into larger and larger squares.",
    "Leaves fewer and fewer shades of each colour.",
    "Holds each picture for longer, so that it moves in steps.",
    "Bright places shine over what is round them.",
    "Light streams out of the brightest places and flares\non a beat. Try a third.",
    "The colours go slowly round, once a minute.",
    "How slowly sliders, presets and effects change.\nAll the way left, they change at once.",
    "Fades to black: for the end of a set.",
    "Goes from preset to preset every so many beats.\nIt leaves out Chrome titles.",
    "Finds the beat in the music at the sound input. It takes\nsome six seconds. In IRIS, pick the input in the Mac toolbar.",
    "The output goes black at once, and comes back as it is by then.\nKey: B.",
    LFO_HELP, LFO_HELP, LFO_HELP,
    "How long a beat takes to rise, up to a second.\nFor Beat and Every 2nd, 4th and 8th beat.",
    "How long it takes to die away, up to four seconds.",
    STEP_HELP, STEP_HELP, STEP_HELP, STEP_HELP, STEP_HELP, STEP_HELP, STEP_HELP, STEP_HELP,
    "When the sequencer goes to the next step. Without beats\nit keeps the last tempo.",
    KNOB_HELP, KNOB_HELP, KNOB_HELP, KNOB_HELP,
    "Beats and tempo from the clock of a MIDI sequencer, such as\nLive. Start puts the LFOs and the sequencer at their beginning.",
    "The MIDI channel it listens to. The clock has none.",
    "What a MIDI note does as well as modulate. Presets\nand effects start at note 36, the first pad of most pads.",
    "After a preset, a MIDI knob moves its slider only once it has\ncome to where that is, so that nothing jumps.",
    ROUTE_HELP, ROUTE_HELP, ROUTE_HELP, ROUTE_HELP, ROUTE_HELP, ROUTE_HELP, ROUTE_HELP, ROUTE_HELP,
    "Which node the output shows. The panel's\neffect alone leaves all of them out.",
    "Draws the nodes as large as the output, not at half its\nwidth and height. Sharper, and a good deal slower.",
    "Tips the effect over, forwards or back. Every effect\nwith depth obeys, in the nodes too.",
    "Turns the effect round. An LFO on it, Ramp up, keeps it turning.",
    "Goes nearer to the effect or away from it. Inside City and\nWormhole it is a longer or a wider lens."
};

static void tip_for(Widget w, char *name, char *text, char *osc)
{
    struct told *t = &told[tolds];

    if (tolds == TELLS) die("TELLS is too small");
    tolds++;
    t->w = w;
    t->name = name;
    t->text = text;
    t->osc = osc;
    t->preset = -1;
    t->group = 0;
}

static void tip_for_group(Widget w, char *name)
{
    static char *group[][2] = {
        { "Picture", "The video as it comes in, before any effect.\nUse this to match the camera or the clip to the show." },
        { "Effect", "What the video goes into, and how it moves.\nThis is what to play during a set." },
        { "Trails", "What is left of the last pictures. A little zoom and turn\nmakes a tunnel out of any effect that moves." },
        { "Finish", "What is done to the whole picture at the end.\nGlow and Light rays suit dark effects such as City." },
        { "Show", "What runs by itself: the presets one after another,\nand the beat from the music." },
        { "LFO", "Low frequency oscillators: they go up and down by themselves.\nRoute one to a slider below." },
        { "Envelope", "The shape of a beat: how fast it rises and dies away." },
        { "Sequencer", "Eight heights, one after another in step with the beat.\nThe lit number is the step it is on." },
        { "MIDI", "What MIDI from a sequencer, a keyboard or knobs does.\nMonitor shows what comes in." },
        { "Knobs", "Four knobs for whatever they are routed to." },
        { "Modulation", "Each line is a route: what moves, the slider it moves, and how\nfar. Several may go to the same slider. Presets keep them." },
        { "Nodes", "Drag an effect or a tool in, and pull cables from the dots on the\nright of boxes to those on the left. Trails and Finish on the\npanel still work on what comes out." },
        { "Status", "The pictures drawn in a second, the video that comes in, what\nyou just did, and what went wrong, if anything did." },
        { "Input", "How the video is taken in. Presets leave all of this alone." },
        { "Output", "How the picture goes out. Presets leave all of this alone." }
    };
    int i;

    for (i = 0; i < (int)(sizeof group / sizeof group[0]); i++)
        if (strcmp(name, group[i][0]) == 0) {
            tip_for(w, name, group[i][1], NULL);
            told[tolds - 1].group = 1;
        }
}

/* What is at x, y of the panel or the patch window, looking from the window `in` down: a control's
 * number, PARAMS and on for the others, -1 for nothing. It goes by the place
 * because Motif drops the events of a grey control. */
static int what_at(Widget shell, int x, int y, Window in, Widget *found)
{
    Window from = XtWindow(shell), child = in;
    Widget w;
    int i;

    while (child != None) {
        in = child;
        if (!XTranslateCoordinates(dpy, from, in, x, y, &x, &y, &child)) return -1;
        from = in;
    }
    for (w = XtWindowToWidget(dpy, in); w != NULL && w != shell; w = XtParent(w)) {
        *found = w;
        for (i = 0; i < PARAMS; i++)
            if (par[i].w != NULL && (w == par[i].w || (par[i].kind == SLIDER && w == XtParent(par[i].w)))) return i;
        for (i = 0; i < tolds; i++)
            if (w == told[i].w) return PARAMS + i;
    }
    return -1;
}

/* The text for one of those; `more` for a click. Returns its name. */
static char *write_tip(char *t, int what, int more)
{
    static char name[64];
    struct told *q = &told[what < PARAMS ? 0 : what - PARAMS];
    struct param *p = &par[what < PARAMS ? what : 0];
    int shape = (int)SET(P_SHAPE);
    char *amount;

    if (what >= PARAMS) {
        if (q->preset >= 0) {
            sprintf(name, "Preset %d", bank * BANK + q->preset + 1);
            t += sprintf(t, "Preset %d: ", bank * BANK + q->preset + 1);
            if (preset_used[bank * BANK + q->preset]) t = write_preset(t, bank * BANK + q->preset);
            else t += sprintf(t, "empty");
            if (more) t += sprintf(t, "\nTick Store first to put what you see now there,\nor Original to get back what came with o2fx.");
        } else {
            strcpy(name, q->name);
            t += sprintf(t, "%s", q->text);
        }
        if (q->preset >= 0) sprintf(t, "\nKey: %d.  OSC: /preset/recall %d", (q->preset + 1) % 10, bank * BANK + q->preset + 1);
        else if (q->osc != NULL) sprintf(t, "\nOSC: %s", q->osc);
        return name;
    }
    strcpy(name, p->label);
    if (what == P_AMOUNT) {
        amount = strstr(shape_help[shape], "Amount: ");
        if (amount != NULL) t += sprintf(t, "%s: %.*s.\nAmount is %s.", shape_name[shape], (int)(amount - shape_help[shape]) - 2,
                                          shape_help[shape], amount + 8);
        else t += sprintf(t, "%s does not use this.", shape_name[shape]);
        if (more) t += sprintf(t, "\nIt means something else in each effect; Help has them all.");
    } else {
        t += sprintf(t, "%s", param_help[what < P_NODE ? what : what - P_OUT + P_NODE]);
    }
    if (more && what == P_SHAPE) t += sprintf(t, "\nNow %s: %s.", shape_name[shape], shape_help[shape]);
    if (more && !XtIsSensitive(p->w)) t += sprintf(t, "\nIt is grey because %s does not use it.", shape_name[shape]);
    t += sprintf(t, "\nOSC: %s", p->osc);
    if (more && p->kind == SLIDER)
        sprintf(t, " 0 to 1; now %.2f, at start %.2f", (SET(what) - p->low) / (p->high - p->low), (p->start - p->low) / (p->high - p->low));
    else if (more && p->kind == SWITCH) sprintf(t, " 0 or 1");
    else if (more) sprintf(t, " 0 to %d; now %d", (int)p->high, (int)SET(what));
    return name;
}

static void hide_tip(void)
{
    if (tip_shell != NULL) XtPopdown(tip_shell);
}

static void show_tip(Widget w, char *text)
{
    XmString s = XmStringCreateLtoR(text, XmFONTLIST_DEFAULT_TAG);
    Dimension high, tip_wide, tip_high;
    Position x, y, below;
    int most;

    if (tip_shell == NULL) {
        tip_shell = XtVaCreatePopupShell("tip", overrideShellWidgetClass, top, XmNallowShellResize, True, XmNsaveUnder, True,
                                         XmNborderWidth, 1, NULL);
        tip_label = XtVaCreateManagedWidget("tiptext", xmLabelWidgetClass, tip_shell, XmNalignment, XmALIGNMENT_BEGINNING,
                                            XmNmarginWidth, 5, XmNmarginHeight, 3, XmNlabelString, s,
                                            XtVaTypedArg, XmNbackground, XmRString, "#ffffcc", 8,
                                            XtVaTypedArg, XmNforeground, XmRString, "black", 6, NULL);
        XtRealizeWidget(tip_shell);
    } else {
        XtVaSetValues(tip_label, XmNlabelString, s, NULL);
    }
    XmStringFree(s);
    XtVaGetValues(tip_shell, XmNwidth, &tip_wide, XmNheight, &tip_high, NULL);
    XtVaGetValues(w, XmNheight, &high, NULL);
    /* Under the control, or over it at the foot of the screen: never under
     * the pointer, where it would hide the control from it. */
    XtTranslateCoords(w, 8, 0, &x, &y);
    below = y + (Position)high + 4;
    if (below + (int)tip_high + 2 > HeightOfScreen(XtScreen(top))) below = y - (Position)tip_high - 6;
    most = WidthOfScreen(XtScreen(top)) - (int)tip_wide - 2;
    if (x > most) x = (Position)most;
    if (x < 0) x = 0;
    XtVaSetValues(tip_shell, XmNx, x, XmNy, below, NULL);
    XtPopup(tip_shell, XtGrabNone);
    XRaiseWindow(dpy, XtWindow(tip_shell));
}

/* When a tip comes and goes: `what` is under the pointer at t. Returns 1 to
 * show it, -1 to take it away. `stay` is how long the one that shows may. */
static int tip_step(double t, int what, double stay)
{
    static int over = -1, shown = 0;
    static double since = 0.0, left = -10.0, wait = TIP_WAIT;

    if (what != over || tip_spent) {
        int was = shown;

        if (shown) left = t;
        shown = 0;
        if (what != over) {
            wait = t - left < 0.5 && !tip_spent ? TIP_NEXT : TIP_WAIT;
            since = t;
            over = what;
            tip_spent = 0;
        }
        return was ? -1 : 0;
    }
    if (shown == 1 && t - since > stay) {
        shown = 0;
        tip_spent = 1;
        left = t;
        return -1;
    }
    if (!shown && what >= 0 && t - since >= wait) {
        shown = 1;
        since = t;
        return 1;
    }
    return 0;
}

/* Ten times a second. */
static void tips(double t)
{
    static double last = 0.0, stay = TIP_STAY;
    static char text[512];
    Window root, child;
    Widget w = NULL, shell;
    unsigned int keys;
    int rx, ry, x, y, n, what = -1;

    if (t - last < 0.1) return;
    last = t;
    for (n = 0; n < 5 && what < 0; n++) {
        w = n == 4 ? hand_button : n == 1 ? patch_box : n == 2 ? nodes_box : setup_box;
        shell = n == 0 ? top : n == 4 ? view_shell : w != NULL ? XtParent(w) : NULL;
        if (asking || !XmToggleButtonGetState(tips_button)) break;
        if (shell == NULL) continue;
        if (!XQueryPointer(dpy, XtWindow(shell), &root, &child, &rx, &ry, &x, &y, &keys)) continue;
        if (child != None) what = what_at(shell, x, y, child, &w);
        if (what >= PARAMS && told[what - PARAMS].group) what = -1;
        if (keys & (Button1Mask | Button2Mask | Button3Mask)) tip_spent = 1;
    }
    switch (tip_step(t, what, stay)) {
    case 1:
        write_tip(text, what, 0);
        stay = strlen(text) / 25.0;
        if (stay < TIP_STAY) stay = TIP_STAY;
        show_tip(w, text);
        break;
    case -1:
        hide_tip();
        break;
    }
}

static void tell_more(int what)
{
    char text[1024], title[80];
    XmString s;

    sprintf(title, "o2fx: %s", write_tip(text, what, 1));
    if (tell_box == NULL) {
        tell_box = XmCreateInformationDialog(top, "tell", NULL, 0);
        XtVaSetValues(tell_box, XmNautoUnmanage, True, NULL);
        XtUnmanageChild(XmMessageBoxGetChild(tell_box, XmDIALOG_CANCEL_BUTTON));
        XtUnmanageChild(XmMessageBoxGetChild(tell_box, XmDIALOG_HELP_BUTTON));
    }
    s = XmStringCreateLtoR(text, XmFONTLIST_DEFAULT_TAG);
    XtVaSetValues(tell_box, XmNmessageString, s, NULL);
    XmStringFree(s);
    XtVaSetValues(XtParent(tell_box), XmNtitle, title, NULL);
    XtManageChild(tell_box);
    XMapRaised(dpy, XtWindow(XtParent(tell_box)));
}

/* Sees what comes before Motif does. Returns 1 for what is not for Motif. */
static int asks(XEvent *e)
{
    static Cursor question = None;
    Widget w;
    int what;

    if (asking) {
        if (e->type == ButtonPress) {
            asked_x = e->xbutton.x;
            asked_y = e->xbutton.y;
            asking = 2;
        } else if (e->type == ButtonRelease && asking == 2) {
            XUngrabPointer(dpy, e->xbutton.time);
            asking = 0;
            tip_spent = 1;
            what = what_at(asked_in, asked_x, asked_y, XtWindow(asked_in), &w);
            if (what >= 0) tell_more(what);
        } else if (e->type == KeyPress && XLookupKeysym(&e->xkey, 0) == XK_Escape) {
            XUngrabPointer(dpy, e->xkey.time);
            asking = 0;
        } else {
            return e->type == ButtonRelease || e->type == KeyPress || e->type == KeyRelease;
        }
        return 1;
    }
    if (e->type != ButtonPress && e->type != KeyPress) return 0;
    tip_spent = 1;
    if (e->type != KeyPress || XLookupKeysym(&e->xkey, 0) != XK_F1 || !(e->xkey.state & ShiftMask)) return 0;
    for (w = XtWindowToWidget(dpy, e->xkey.window); w != NULL && !XtIsShell(w); w = XtParent(w)) ;
    if (w != top && (patch_box == NULL || w != XtParent(patch_box)) && (nodes_box == NULL || w != XtParent(nodes_box)) &&
        (setup_box == NULL || w != XtParent(setup_box)) && w != view_shell) return 0;
    asked_in = w;
    if (question == None) question = XCreateFontCursor(dpy, XC_question_arrow);
    if (XGrabPointer(dpy, XtWindow(asked_in), False, ButtonPressMask | ButtonReleaseMask, GrabModeAsync, GrabModeAsync, None, question,
                     e->xkey.time) == GrabSuccess) asking = 1;
    return 1;
}

/* A number was pressed, here or on the keyboard. */
static void press_preset(int n)
{
    char *text;

    if (XmToggleButtonGetState(store_button)) {
        /* With the name as it stands there, Return or not. */
        text = XmTextFieldGetString(name_field);
        set_name(name_now, text);
        XtFree(text);
        store_preset(n);
        XmToggleButtonSetState(store_button, False, False);
    } else if (XmToggleButtonGetState(original_button)) {
        keep_look(n, 0);
        original_preset(n);
        save_presets();
        XmToggleButtonSetState(original_button, False, False);
        if (preset_used[n]) recall_preset(n);
        else say("That preset is empty now. Undo brings it back");
    } else {
        recall_preset(n);
        return;
    }
    if (help_box != NULL && XtIsManaged(help_box)) XmTextSetString(help_text, write_help());
}

static void on_preset(Widget w, XtPointer which, XtPointer call)
{
    (void)w;
    (void)call;
    press_preset(bank * BANK + *(int *)which);
}

static void turn_bank(int by)
{
    bank = (bank + by + PRESETS / BANK) % (PRESETS / BANK);
}

static void on_bank(Widget w, XtPointer which, XtPointer call)
{
    (void)w;
    (void)call;
    turn_bank(*(int *)which);
}

static void on_undo(Widget w, XtPointer which, XtPointer call)
{
    (void)w;
    (void)which;
    (void)call;
    undo();
}

/* Store and Original: one at a time. */
static void on_either(Widget w, XtPointer other, XtPointer call)
{
    (void)call;
    if (XmToggleButtonGetState(w)) XmToggleButtonSetState(*(Widget *)other, False, False);
}

static void on_reset(Widget w, XtPointer which, XtPointer call)
{
    int i;

    (void)w;
    (void)which;
    (void)call;
    keep_look(-1, 1);
    for (i = 0; i < PARAMS; i++) if (!SETUP(i) || i == P_AUTO || i == P_LISTEN) set_param(i, par[i].start);
    preset_on = -1;
    name_now[0] = 0;
    name_stale = 1;
    say("Everything is back at its start. Undo brings back what you had");
    boxes_untidy = board_stale = 1;
    send_all();
}

static void on_input_before(Widget w, XtPointer a, XtPointer b)
{
    input_before();
}

static void on_input(Widget w, XtPointer a, XtPointer b)
{
    input_choose(0);
}

static void on_beat(Widget w, XtPointer which, XtPointer call)
{
    (void)w;
    (void)which;
    (void)call;
    beat_told = now();
    kick(1.0f);
}

static void on_sure(Widget w, XtPointer which, XtPointer call)
{
    (void)w;
    (void)which;
    (void)call;
    quit = 1;
}

/* One press in the middle of a show must not end it. */
static void ask_quit(void)
{
    XmString s, yes, no;

    if (quit_box == NULL) {
        s = XmStringCreateLtoR("End o2fx? The picture stops for whoever is watching it.\nPresets are kept, and it starts again as it is now.", XmFONTLIST_DEFAULT_TAG);
        yes = XmStringCreateLocalized("Quit");
        no = XmStringCreateLocalized("Cancel");
        quit_box = XmCreateQuestionDialog(top, "sure", NULL, 0);
        XtVaSetValues(quit_box, XmNmessageString, s, XmNokLabelString, yes, XmNcancelLabelString, no,
                      XmNdefaultButtonType, XmDIALOG_CANCEL_BUTTON, NULL);
        XtVaSetValues(XtParent(quit_box), XmNtitle, "o2fx: quit", NULL);
        XtUnmanageChild(XmMessageBoxGetChild(quit_box, XmDIALOG_HELP_BUTTON));
        XtAddCallback(quit_box, XmNokCallback, on_sure, NULL);
        XmStringFree(s);
        XmStringFree(yes);
        XmStringFree(no);
    }
    XtManageChild(quit_box);
    XMapRaised(dpy, XtWindow(XtParent(quit_box)));
}

static void on_quit(Widget w, XtPointer which, XtPointer call)
{
    (void)w;
    (void)which;
    (void)call;
    ask_quit();
}

/* The keys that play. Returns 1 for one of them, which Motif is not to see. */
static int hot_key(XEvent *e, int in_panel)
{
    static KeyCode up_key = 0;
    static Time up_at = 0;
    KeySym k = XLookupKeysym(&e->xkey, 0);
    Widget w, at;
    int again;

    if (e->type == KeyRelease) {
        up_key = (KeyCode)e->xkey.keycode;
        up_at = e->xkey.time;
        return 0;
    }
    if (e->xkey.state & (ControlMask | Mod1Mask)) return 0;
    if (in_panel) {
        for (w = XtWindowToWidget(dpy, e->xkey.window); w != NULL && !XtIsShell(w); w = XtParent(w)) ;
        if (w == NULL || (w != top && (patch_box == NULL || w != XtParent(patch_box)) && (nodes_box == NULL || w != XtParent(nodes_box)) &&
                          (setup_box == NULL || w != XtParent(setup_box)) && w != view_shell)) return 0;
        at = XmGetFocusWidget(w);
        if (at != NULL && XmIsTextField(at)) {
            if (k != XK_Escape) return 0;
            leave_text();
            return 1;
        }
    }
    /* A key held down comes again and again: it counts once. */
    again = e->xkey.keycode == up_key && e->xkey.time - up_at < 3;
    switch (k) {
    case XK_space:
        if (!again) {
            beat_told = now();
            kick(1.0f);
        }
        return 1;
    case XK_b: case XK_f:
        if (!again) {
            set_param(k == XK_b ? P_BLACK : P_FREEZE, !ON(k == XK_b ? P_BLACK : P_FREEZE));
            osc_send(k == XK_b ? P_BLACK : P_FREEZE);
        }
        return 1;
    case XK_z: case XK_u:
        if (!again) undo();
        return 1;
    case XK_bracketleft: turn_bank(-1); return 1;
    case XK_bracketright: turn_bank(1); return 1;
    }
    if (k >= XK_0 && k <= XK_9) {
        if (!again) press_preset(bank * BANK + (k == XK_0 ? 9 : (int)(k - XK_1)));
        return 1;
    }
    return 0;
}

/* The right button on a slider puts it back. */
static int to_start(XEvent *e)
{
    Widget w;
    int i;

    if (e->type != ButtonPress || e->xbutton.button != Button3) return 0;
    for (w = XtWindowToWidget(dpy, e->xbutton.window); w != NULL && !XtIsShell(w); w = XtParent(w))
        for (i = 0; i < PARAMS; i++)
            if (par[i].kind == SLIDER && par[i].w == w) {
                keep_look(-1, 0);
                set_param(i, par[i].start);
                osc_send(i);
                say_value(i);
                return 1;
            }
    return 0;
}

/* A manager, label or button with a text of its own. */
static Widget make(WidgetClass class, Widget parent, char *name, char *text)
{
    XmString s = XmStringCreateLocalized(text);
    Widget w = XtVaCreateManagedWidget(name, class, parent, XmNlabelString, s, NULL);

    XmStringFree(s);
    return w;
}

/* Under `above`, or at the top of the form it is in, from `left` to `right`
 * in hundredths of the width, which it follows. */
static void place(Widget w, Widget above, int left, int right)
{
    XtVaSetValues(w, XmNleftAttachment, XmATTACH_POSITION, XmNleftPosition, left,
                  XmNrightAttachment, XmATTACH_POSITION, XmNrightPosition, right, NULL);
    if (above == NULL) XtVaSetValues(w, XmNtopAttachment, XmATTACH_FORM, NULL);
    else XtVaSetValues(w, XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, above, NULL);
}

/* Control p under `above`, or beside `beside`. Returns what is at its place in
 * the column. */
static Widget make_control(Widget column, int p, Widget above, Widget beside)
{
    struct param *q = &par[p];
    struct pick *picks;
    char **names;
    XmString s;
    Widget row, menu, b;
    int i;

    switch (q->kind) {
    case SLIDER:
        row = XtVaCreateManagedWidget("row", xmFormWidgetClass, column, NULL);
        b = make(xmLabelWidgetClass, row, "name", q->label);
        XtVaSetValues(b, XmNleftAttachment, XmATTACH_FORM, XmNtopAttachment, XmATTACH_FORM,
                      XmNbottomAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_POSITION, XmNrightPosition, 35,
                      XmNalignment, XmALIGNMENT_BEGINNING, NULL);
        q->w = XtVaCreateManagedWidget("slider", xmScaleWidgetClass, row, XmNorientation, XmHORIZONTAL,
                                       XmNminimum, 0, XmNmaximum, 1000, XmNwidth, 190,
                                       XmNleftAttachment, XmATTACH_POSITION, XmNleftPosition, 35,
                                       XmNrightAttachment, XmATTACH_FORM, XmNtopAttachment, XmATTACH_FORM,
                                       XmNbottomAttachment, XmATTACH_FORM, NULL);
        XtAddCallback(q->w, XmNvalueChangedCallback, on_slider, (XtPointer)q);
        XtAddCallback(q->w, XmNdragCallback, on_slider, (XtPointer)q);
        place(row, above, 0, 100);
        break;
    case SWITCH:
        q->w = make(xmToggleButtonWidgetClass, column, "switch", q->label);
        XtVaSetValues(q->w, XmNalignment, XmALIGNMENT_BEGINNING, NULL);
        XtAddCallback(q->w, XmNvalueChangedCallback, on_switch, (XtPointer)q);
        row = q->w;
        if (beside == NULL) {
            place(row, above, 0, 50);
        } else {
            place(row, NULL, 50, 100);
            XtVaSetValues(row, XmNtopAttachment, XmATTACH_OPPOSITE_WIDGET, XmNtopWidget, beside, XmNtopOffset, 0, NULL);
        }
        break;
    default:
        menu = XmCreatePulldownMenu(column, "shapes", NULL, 0);
        names = choice_names(p);
        if (q->high > 30.0f) XtVaSetValues(menu, XmNpacking, XmPACK_COLUMN, XmNnumColumns, 2, NULL);       /* or it is higher than the screen */
        picks = (struct pick *)malloc(((int)q->high + 1) * sizeof *picks);
        if (picks == NULL) die("out of memory");
        for (i = 0; i <= (int)q->high; i++) {
            picks[i].p = p;
            picks[i].i = i;
            /* The patch window has hundreds: gadgets need no window each. */
            b = make(p < P_PANEL ? xmPushButtonWidgetClass : xmPushButtonGadgetClass, menu, "shape", names[i]);
            XtAddCallback(b, XmNactivateCallback, on_choice, (XtPointer)&picks[i]);
        }
        s = XmStringCreateLocalized(p < P_ROUTE || p >= P_OUT ? q->label : p >= P_NODE || (p - P_ROUTE) % 3 == 0 ? "" : "to");
        q->w = XtVaCreateManagedWidget("choice", xmRowColumnWidgetClass, column, XmNrowColumnType, XmMENU_OPTION,
                                       XmNsubMenuId, menu, XmNlabelString, s, NULL);
        XmStringFree(s);
        row = q->w;
        place(row, above, 0, 100);
        break;
    }
    q->stale = 1;
    return row;
}

/* Bring the panel up to what OSC and the presets set. */
static void show_nodes(void);
static void show_presets(void);
static int nodes_on = 0;                /* the picture is theirs */
static void draw_board(void);

static void show_wheel(int p);

static void show_values(void)
{
    static int lit = 0, shape_was = -1, view_was = 1, hd_was = 0, step_was = -1;
    static Pixel plain, pressed;
    WidgetList kids;
    Widget menu;
    int i;

    /* The Beat button lights with every beat, wherever it came from. */
    if ((beat > 0.35f) != lit) {
        if (plain == pressed) XtVaGetValues(beat_button, XmNbackground, &plain, XmNarmColor, &pressed, NULL);
        lit = !lit;
        XtVaSetValues(beat_button, XmNbackground, lit ? pressed : plain, NULL);
    }

    /* So does the number of the sequencer's step: its two colours change places. */
    if (patch_box != NULL && step_now != step_was) {
        Pixel ink, paper;

        for (i = 0; i < STEPS_LONG; i++) {
            if (i != step_was && i != step_now) continue;
            XtVaGetValues(step_lamp[i], XmNforeground, &ink, XmNbackground, &paper, NULL);
            XtVaSetValues(step_lamp[i], XmNforeground, paper, XmNbackground, ink, NULL);
        }
        step_was = step_now;
    }

    /* What no shape uses is grey. */
    i = in_use(CITY);
    if (in_use(NET) || in_use(MESH) || (i && !ON(P_STREETS))) i += 2;
    if (in_use(POLY)) i += 4;
    if (i != shape_was) {
        shape_was = i;
        XtSetSensitive(par[P_VIEW].w, (i & 2) != 0);
        XtSetSensitive(par[P_WALLS].w, i & 1);
        XtSetSensitive(par[P_PULSE].w, i & 1);
        XtSetMappedWhenManaged(par[P_STREETS].w, i & 1);        /* its place stays free */
        XtSetSensitive(par[P_FORM].w, (i & 4) != 0);
    }

    /* HD comes in whole frames, with no fields to smooth or swap: both show as
     * off, and as they were set once HD is off again. */
    if (setup_box != NULL && ON(P_HD) != hd_was) {
        hd_was = !hd_was;
        XtSetSensitive(par[P_SMOOTH].w, !hd_was);
        XtSetSensitive(par[P_SWAP].w, !hd_was);
        par[P_SMOOTH].stale = par[P_SWAP].stale = 1;
    }

    if (view_shell != NULL && view_used() != view_was) {
        view_was = !view_was;
        for (i = P_ROTX; i <= P_DOLLY; i++) XtSetSensitive(par[i].w, view_was);
        XtSetSensitive(home_button, view_was);
    }

    if (midi_stale && midi_label != NULL) {
        XmString s = XmStringCreateLocalized(midi_text);

        XtVaSetValues(midi_label, XmNlabelString, s, NULL);
        XmStringFree(s);
        midi_stale = 0;
    }
    if (title_stale) XmTextFieldSetString(title_field, title_now());
    title_stale = 0;
    for (i = P_NODE; i <= P_OUT; i++) {         /* these are in the drawing */
        board_stale |= par[i].stale;
        par[i].stale = 0;
    }
    show_nodes();
    show_presets();
    if (board_stale) {
        board_stale = 0;
        draw_board();
    }
    for (i = 0; i < PARAMS; i++) {
        if (!par[i].stale || par[i].w == NULL) continue;    /* the patch window may not be there yet */
        par[i].stale = 0;
        switch (par[i].kind) {
        case SLIDER:
            if (i >= P_ROTX) {
                show_wheel(i);
                break;
            }
            if (i >= P_KNOB && i < P_KNOB + KNOBS) {
                SgDialSetValue(par[i].w, (int)(1000.0f * SET(i) + 0.5f));
                break;
            }
            XmScaleSetValue(par[i].w, (int)(1000.0f * (SET(i) - par[i].low) / (par[i].high - par[i].low) + 0.5f));
            break;
        case SWITCH:
            XmToggleButtonSetState(par[i].w, ON(i) && !((i == P_SMOOTH || i == P_SWAP) && ON(P_HD)), False);
            break;
        case CHOICE:
            XtVaGetValues(par[i].w, XmNsubMenuId, &menu, NULL);
            XtVaGetValues(menu, XmNchildren, &kids, NULL);
            XtVaSetValues(par[i].w, XmNmenuHistory, kids[i == P_SHAPE && nodes_on ? SHAPES : (int)SET(i)], NULL);
            if (i == P_SHAPE) {
                XtVaGetValues(feed_menu, XmNsubMenuId, &menu, NULL);
                XtVaGetValues(menu, XmNchildren, &kids, NULL);
                XtVaSetValues(feed_menu, XmNmenuHistory, kids[(int)SET(i)], NULL);
            }
            break;
        }
    }
}

/* The line at the bottom. A label would clear itself and draw again a moment
 * later, with a picture put out between the two: it would flash. This draws
 * letters and ground at once. */
static char status_text[160] = "Waiting for video";

static void draw_status(void)
{
    static GC gc = NULL;
    static XmFontList font;
    XmString s;
    Dimension width;

    if (!XtIsRealized(status_area)) return;
    if (gc == NULL) {
        XGCValues v;

        XtVaGetValues(status_area, XmNforeground, &v.foreground, XmNbackground, &v.background, NULL);
        XtVaGetValues(store_button, XmNfontList, &font, NULL);
        gc = XCreateGC(dpy, XtWindow(status_area), GCForeground | GCBackground, &v);
    }
    s = XmStringCreateLocalized(status_text);
    width = XmStringWidth(font, s);
    XmStringDrawImage(dpy, XtWindow(status_area), font, s, gc, 4, 2, width, XmALIGNMENT_BEGINNING, XmSTRING_DIRECTION_L_TO_R, NULL);
    /* What a longer text left behind it. */
    XClearArea(dpy, XtWindow(status_area), 4 + width, 0, 0, 0, False);
    XmStringFree(s);
}

static void on_status(Widget w, XtPointer which, XtPointer call)
{
    (void)w;
    (void)which;
    (void)call;
    draw_status();
}

static void set_status(const char *text)
{
    if (strcmp(text, status_text) == 0) return;
    strncpy(status_text, text, sizeof status_text - 1);
    draw_status();
}

/* ---------------------------------------------------------- patch window */

static Widget make_frame(Widget parent, char *title, char *help, int left, int right, Widget above)
{
    Widget frame = XtVaCreateManagedWidget("frame", xmFrameWidgetClass, parent, NULL), b;

    place(frame, above, left, right);
    tip_for_group(frame, help);
    b = make(xmLabelWidgetClass, frame, "title", title);
    XtVaSetValues(b, XmNchildType, XmFRAME_TITLE_CHILD, NULL);
    return XtVaCreateManagedWidget("column", xmFormWidgetClass, frame, XmNverticalSpacing, 3, NULL);
}

/* A slider without its name, from `left` to `right` of the row. */
static void make_bare(Widget row, int p, int left, int right, int up)
{
    struct param *q = &par[p];

    q->w = XtVaCreateManagedWidget("slider", xmScaleWidgetClass, row, XmNorientation, up ? XmVERTICAL : XmHORIZONTAL,
                                   XmNminimum, 0, XmNmaximum, 1000, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM,
                                   XmNleftAttachment, XmATTACH_POSITION, XmNleftPosition, left,
                                   XmNrightAttachment, XmATTACH_POSITION, XmNrightPosition, right, NULL);
    if (up) XtVaSetValues(q->w, XmNheight, 90, NULL);
    else XtVaSetValues(q->w, XmNwidth, 190, NULL);
    XtAddCallback(q->w, XmNvalueChangedCallback, on_slider, (XtPointer)q);
    XtAddCallback(q->w, XmNdragCallback, on_slider, (XtPointer)q);
    q->stale = 1;
}

static void on_patch_close(Widget w, XtPointer which, XtPointer call)
{
    (void)w;
    (void)which;
    (void)call;
    XtUnmanageChild(patch_box);
}

static void on_unplug(Widget w, XtPointer which, XtPointer call)
{
    int i;

    (void)w;
    (void)which;
    (void)call;
    keep_look(-1, 0);
    for (i = 0; i < ROUTES; i++) {
        set_param(P_ROUTE + 3 * i, FROM_NONE);
        osc_send(P_ROUTE + 3 * i);
    }
}

/* Made when it is first asked for: it has some four hundred entries in menus. */
static void on_monitor(Widget w, XtPointer which, XtPointer call);

static void on_learn(Widget w, XtPointer which, XtPointer call)
{
    (void)w;
    (void)which;
    learning = ((XmToggleButtonCallbackStruct *)call)->set;
    learn_param = -1;
    midi_say(learning ? "Learn: move a control here first" : "");
}

static void on_find_midi(Widget w, XtPointer which, XtPointer call)
{
    (void)w;
    (void)which;
    (void)call;
    open_midi();
}

static void on_usual_cc(Widget w, XtPointer which, XtPointer call)
{
    int i;

    (void)w;
    (void)which;
    (void)call;
    for (i = 0; i < CCS; i++) cc_param[i] = usual_cc(i);
    save_presets();
    midi_say("MIDI controls are as they come with o2fx");
}

/* A knob as SGI drew them, over its name. */
static void make_dial(Widget column, int p, int left, int right)
{
    Widget b, row = XtVaCreateManagedWidget("dial", xmFormWidgetClass, column, NULL);

    place(row, NULL, left, right);
    par[p].w = XtVaCreateManagedWidget("knob", sgDialWidgetClass, row, XmNminimum, 0, XmNmaximum, 1000, SgNstartAngle, 210, SgNangleRange, 300,
                                       SgNdialMarkers, 11, SgNmarkerLength, 6, XmNwidth, 62, XmNheight, 62, XmNtopAttachment, XmATTACH_FORM,
                                       XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, NULL);
    XtAddCallback(par[p].w, XmNvalueChangedCallback, on_slider, (XtPointer)&par[p]);
    XtAddCallback(par[p].w, XmNdragCallback, on_slider, (XtPointer)&par[p]);
    b = make(xmLabelWidgetClass, row, "name", par[p].label);
    place(b, par[p].w, 0, 100);
    par[p].stale = 1;
}

static void on_patch(Widget w, XtPointer which, XtPointer call)
{
    Widget b, c, column, above, last = NULL, row;
    int i, k;
    char name[8];

    (void)w;
    (void)which;
    (void)call;
    if (patch_box == NULL) {
        patch_box = XmCreateFormDialog(top, "patch", NULL, 0);
        XtVaSetValues(patch_box, XmNautoUnmanage, False, XmNhorizontalSpacing, 6, XmNverticalSpacing, 6, NULL);
        XtVaSetValues(XtParent(patch_box), XmNtitle, "o2fx modulation", XmNdeleteResponse, XmUNMAP, NULL);
        for (i = 0; i < LFOS; i++) {
            column = make_frame(patch_box, par[P_LFO + 3 * i].group, "LFO", i * 33, i == 2 ? 100 : i * 33 + 33, NULL);
            above = make_control(column, P_LFO + 3 * i, NULL, NULL);
            above = make_control(column, P_LFO + 3 * i + 1, above, NULL);
            make_control(column, P_LFO + 3 * i + 2, above, NULL);
            last = XtParent(column);
        }
        column = make_frame(patch_box, "Sequencer", "Sequencer", 0, 50, last);
        above = XtVaCreateManagedWidget("steps", xmFormWidgetClass, column, NULL);
        place(above, NULL, 0, 100);
        for (i = 0; i < STEPS_LONG; i++) {
            /* Each in a form of its own, so that a tip knows which it is. */
            row = XtVaCreateManagedWidget("step", xmFormWidgetClass, above, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM,
                                          XmNleftAttachment, XmATTACH_POSITION, XmNleftPosition, i * 12 + 2,
                                          XmNrightAttachment, XmATTACH_POSITION, XmNrightPosition, i * 12 + 14, NULL);
            make_bare(row, P_STEP + i, 10, 90, 1);
            sprintf(name, "%d", i + 1);
            b = step_lamp[i] = make(xmLabelWidgetClass, row, "number", name);
            XtVaSetValues(b, XmNleftAttachment, XmATTACH_POSITION, XmNleftPosition, 10, XmNrightAttachment, XmATTACH_POSITION,
                          XmNrightPosition, 90, XmNbottomAttachment, XmATTACH_FORM, NULL);
            XtVaSetValues(par[P_STEP + i].w, XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, b, XmNbottomOffset, 2, NULL);
        }
        make_control(column, P_PACE, above, NULL);
        b = XtParent(column);
        column = make_frame(patch_box, "Envelope", "Envelope", 50, 100, last);
        make_control(column, P_DECAY, make_control(column, P_ATTACK, NULL, NULL), NULL);
        c = make_frame(patch_box, "Knobs", "Knobs", 50, 100, XtParent(column));
        for (i = 0; i < KNOBS; i++) make_dial(c, P_KNOB + i, i * 25, i * 25 + 25);
        c = XtParent(c);
        /* As deep as each other. */
        XtVaSetValues(b, XmNbottomAttachment, XmATTACH_OPPOSITE_WIDGET, XmNbottomWidget, c, XmNbottomOffset, 0, NULL);
        column = make_frame(patch_box, "MIDI", "MIDI", 0, 100, c);
        c = XtParent(column);
        row = XtVaCreateManagedWidget("midi", xmFormWidgetClass, column, NULL);
        place(row, NULL, 0, 100);
        place(make_control(row, P_CLOCK, NULL, NULL), NULL, 0, 16);
        learn_button = make(xmToggleButtonWidgetClass, row, "learn", "Learn");
        XtAddCallback(learn_button, XmNvalueChangedCallback, on_learn, NULL);
        place(learn_button, NULL, 16, 27);
        place(make_control(row, P_PICKUP, NULL, NULL), NULL, 27, 40);
        tip_for(learn_button, "Learn", "Puts a control on a MIDI knob: move the control here,\nthen the knob. Untick it when done. It is kept.", NULL);
        place(make_control(row, P_CHANNEL, NULL, NULL), NULL, 40, 63);
        place(make_control(row, P_NOTES, NULL, NULL), NULL, 63, 100);
        above = row;
        row = XtVaCreateManagedWidget("midi", xmFormWidgetClass, column, NULL);
        place(row, above, 0, 100);
        midi_label = make(xmLabelWidgetClass, row, "ports", " ");
        XtVaSetValues(midi_label, XmNalignment, XmALIGNMENT_BEGINNING, XmNrecomputeSize, False, NULL);
        place(midi_label, NULL, 0, 51);
        midi_stale = 1;
        b = make(xmPushButtonWidgetClass, row, "monitor", "Monitor");
        XtAddCallback(b, XmNactivateCallback, on_monitor, NULL);
        place(b, NULL, 52, 67);
        tip_for(b, "Monitor", "Shows the MIDI that comes in, and what it moves.", NULL);
        b = make(xmPushButtonWidgetClass, row, "find", "Find MIDI");
        XtAddCallback(b, XmNactivateCallback, on_find_midi, NULL);
        place(b, NULL, 68, 83);
        tip_for(b, "Find MIDI", "Looks again for the MIDI ports of IRIX:\npress it after startmidi.", NULL);
        b = make(xmPushButtonWidgetClass, row, "usual", "Usual CCs");
        XtAddCallback(b, XmNactivateCallback, on_usual_cc, NULL);
        place(b, NULL, 84, 100);
        tip_for(b, "Usual CCs", "Forgets what was learned: MIDI controls do again\nwhat Help lists.", NULL);
        column = make_frame(patch_box, "Modulation", "Modulation", 0, 100, c);
        above = NULL;
        for (i = 0; i < ROUTES; i++) {
            row = XtVaCreateManagedWidget("route", xmFormWidgetClass, column, NULL);
            place(row, above, 0, 100);
            sprintf(name, "%d", i + 1);
            b = make(xmLabelWidgetClass, row, "name", name);
            XtVaSetValues(b, XmNleftAttachment, XmATTACH_FORM, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, NULL);
            for (k = 0; k < 2; k++) {
                b = make_control(row, P_ROUTE + 3 * i + k, NULL, NULL);
                place(b, NULL, k == 0 ? 4 : 36, k == 0 ? 36 : 67);
            }
            make_bare(row, P_ROUTE + 3 * i + 2, 68, 100, 0);
            above = row;
        }
        c = make(xmPushButtonWidgetClass, patch_box, "close", "Close");
        XtVaSetValues(c, XmNrightAttachment, XmATTACH_FORM, XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, XtParent(column),
                      XmNbottomAttachment, XmATTACH_FORM, NULL);
        XtAddCallback(c, XmNactivateCallback, on_patch_close, NULL);
        b = make(xmPushButtonWidgetClass, patch_box, "unplug", "All off");
        XtVaSetValues(b, XmNleftAttachment, XmATTACH_FORM, XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, XtParent(column),
                      XmNbottomAttachment, XmATTACH_FORM, NULL);
        XtAddCallback(b, XmNactivateCallback, on_unplug, NULL);
        tip_for(b, "All off", "Turns every route off. The sliders go back\nto where they are set.", NULL);
        show_values();
    }
    XtManageChild(patch_box);
    XMapRaised(dpy, XtWindow(XtParent(patch_box)));
}

/* ---- the nodes' window */

static void on_nodes_close(Widget w, XtPointer which, XtPointer call)
{
    (void)w;
    (void)which;
    (void)call;
    XtUnmanageChild(nodes_box);
}

/* --------------------------------------------------------- nodes window */

/* A drawing of the nodes to work on: boxes to drag, and cables to pull from
 * the dot on the right of one to a dot on the left of another. */
enum { BOX_VIDEO = NODES, BOX_EFFECT, BOX_OUT };
enum { DRAG_NONE, DRAG_BOX, DRAG_NEW, DRAG_CABLE, DRAG_BACK, DRAG_BAR };     /* back: from an input to what it takes */
#define BOARD_W 1000
#define BOARD_H 480
#define PICKS 8                 /* what there is, in columns at the top */
#define PICK_LINE 17
#define PICK_ROWS 6
#define PICK_H (PICK_ROWS * PICK_LINE + 26)
#define NODE_W 136
#define NODE_H 60
#define SHAPE_H 42              /* an effect has no sliders of its own */
#define END_W 66                /* Video and Output */
#define END_H 24
#define MAIN_W 122              /* the effect of the panel, with its name */
#define MAIN_H 40
#define ROW 17                  /* a channel of a mix */
#define BAR_AT 72
#define BAR_W (NODE_W - BAR_AT - 8)
#define CURVE 24
#define CABLES 10
#define KIND_AT(i) ((int)SET(P_NODE + NODE_HAS * (i)))

static int through(int in);
static int shown_in(void);
static int source_at(int x, int y, int only_dot);
static Widget board = NULL, nodes_label;
static Pixmap board_pix = None;
static GC board_gc;
static XFontStruct *board_font;
static Pixel board_back, board_ink, board_light, board_dark, board_grey, board_cable[CABLES];
static int board_w = BOARD_W, board_h = BOARD_H, pix_w = 0, pix_h = 0;
static int dragging = DRAG_NONE, drag_box, drag_kind, drag_param, drag_from, drag_input, drag_x, drag_y, grab_x, grab_y, moved;
static char *board_usual = "Drag an effect or a tool from the top. Pull a cable between the dot on the right of a box and one on the left of another. Right-click takes a box away.";
static char *board_says = NULL, board_told[80];

/* With Learn on, what was last touched here waits for a MIDI control. */
static void board_learn(int p)
{
    static char text[120];

    if (!learning) return;
    learn_from(p);
    sprintf(text, "Learn: now move the MIDI control for %s.", p == P_OUT ? "the output" : par[p].label);
    board_says = text;
}

static int box_in_use(int b)
{
    return b >= NODES || KIND_AT(b) != NODE_OFF;
}

static int box_wide(int b)
{
    return b < NODES ? NODE_W : b == BOX_EFFECT ? MAIN_W : END_W;
}

/* A mix has four channels at least, and one more than are in use. */
static int rows_of(int b)
{
    int k, n = 4;

    if (KIND_AT(b) != NODE_MIX) return ins_of(KIND_AT(b));
    for (k = 0; k < NODE_INS; k++) if (through((int)SET(IN_AT(b, k))) != IN_NONE && k + 2 > n) n = k + 2;
    return n > NODE_INS ? NODE_INS : n;
}

static int box_high(int b)
{
    if (b >= NODES) return b == BOX_EFFECT ? MAIN_H : END_H;
    if (KIND_AT(b) == NODE_MIX) return 26 + ROW * rows_of(b);
    return is_shape(KIND_AT(b)) ? SHAPE_H : NODE_H;
}

static int has_amount(int kind)
{
    return kind > NODE_MIX && !is_shape(kind);
}

static int has_move(int kind)
{
    return kind == NODE_SPLIT || kind == NODE_COLOUR || kind == NODE_MOVE || kind == NODE_FOLD || kind == NODE_FEEDBACK || (kind >= NODE_EDGES && kind <= NODE_SAME && kind != NODE_SHARPEN);
}

static int box_of(int in)
{
    return in == IN_VIDEO ? BOX_VIDEO : in == IN_EFFECT ? BOX_EFFECT : in - IN_NODE;
}

/* Each box has a colour for the cables from it. */
static Pixel colour_of(int b)
{
    return board_cable[b == BOX_VIDEO ? 0 : b == BOX_EFFECT ? CABLES - 1 : b + 1];
}

/* Where a cable goes in: an input of a node, from 0, or 0 of the output. */
static void in_dot(int b, int input, int *x, int *y)
{
    *x = box_x[b];
    *y = box_y[b] + (b == BOX_OUT ? END_H / 2 : 28 + input * (KIND_AT(b) == NODE_MIX ? ROW : 19));
}

static void out_dot(int b, int *x, int *y)
{
    *x = box_x[b] + box_wide(b);
    *y = box_y[b] + (b < NODES ? box_high(b) / 2 + 7 : box_high(b) / 2);
}

static void keep_inside(int b)
{
    if (box_x[b] > board_w - box_wide(b) - 10) box_x[b] = board_w - box_wide(b) - 10;
    if (box_y[b] > board_h - box_high(b) - 24) box_y[b] = board_h - box_high(b) - 24;
    if (box_x[b] < 10) box_x[b] = 10;
    if (box_y[b] < PICK_H + 4) box_y[b] = PICK_H + 4;
}

/* All in columns from left to right, each to the right of what it takes. */
static void tidy_boxes(void)
{
    int depth[NODES], count[NODES + 1], tall[NODES + 1], at[NODES + 1], i, k, d, in, most = 1, pass, wide, gap, room = board_h - PICK_H - 34;

    for (i = 0; i < NODES; i++) depth[i] = 1;
    for (i = 0; i <= NODES; i++) count[i] = tall[i] = 0;
    for (pass = 0; pass < NODES; pass++)
        for (i = 0; i < NODES; i++)
            for (k = 0; box_in_use(i) && k < ins_of(KIND_AT(i)); k++) {
                in = through((int)SET(IN_AT(i, k))) - IN_NODE;
                /* What goes round in a ring stays where it is after so many. */
                if (in >= 0 && in < NODES && in != i && depth[in] >= depth[i] && depth[in] < NODES && pass < NODES - 1) depth[i] = depth[in] + 1;
            }
    for (i = 0; i < NODES; i++)
        if (box_in_use(i)) {
            count[depth[i]]++;
            tall[depth[i]] += box_high(i);
            if (depth[i] > most) most = depth[i];
        }
    wide = (board_w - MAIN_W - END_W - 50) / most;
    if (wide > NODE_W + 40) wide = NODE_W + 40;
    for (d = 1; d <= NODES; d++) {
        gap = count[d] > 0 ? (room - tall[d]) / count[d] : 0;
        if (gap > 24) gap = 24;
        tall[d] = gap;          /* now what lies between two */
        at[d] = 0;
        for (i = 0; i < NODES; i++) if (box_in_use(i) && depth[i] == d) at[d] += box_high(i) + gap;
        at[d] = PICK_H + 6 + (room - at[d] + gap) / 2;
        /* Up and down in turn, or a cable past the next one would lie behind it. */
        if (most > 2 && count[d] < 3) at[d] += d % 2 ? -36 : 36;
    }
    for (i = 0; i < NODES; i++) {
        if (!box_in_use(i)) {
            box_x[i] = -1;
            continue;
        }
        d = depth[i];
        box_x[i] = 10 + MAIN_W + 26 + (d - 1) * wide;
        box_y[i] = at[d];
        at[d] += box_high(i) + tall[d];
        keep_inside(i);
    }
    box_x[BOX_VIDEO] = box_x[BOX_EFFECT] = 10;
    box_y[BOX_VIDEO] = PICK_H + 8 + room / 3;
    box_y[BOX_EFFECT] = PICK_H + 8 + 2 * room / 3;
    box_x[BOX_OUT] = board_w - END_W - 10;
    box_y[BOX_OUT] = PICK_H + 8 + room / 2;
    boxes_untidy = 0;
}

static int boxes_meet(int a, int b)
{
    return box_x[a] < box_x[b] + box_wide(b) + 8 && box_x[b] < box_x[a] + box_wide(a) + 8
        && box_y[a] < box_y[b] + box_high(b) + 8 && box_y[b] < box_y[a] + box_high(a) + 8;
}

/* A node that OSC or a preset put in use has no place yet. */
static void find_place(int b)
{
    int x, y, i;

    for (x = 160; x < board_w - NODE_W - END_W; x += 30)
        for (y = PICK_H + 8; y < board_h - box_high(b) - 24; y += 20) {
            box_x[b] = x;
            box_y[b] = y;
            for (i = 0; i <= BOX_OUT; i++) if (i != b && box_in_use(i) && box_x[i] >= 0 && boxes_meet(b, i)) break;
            if (i > BOX_OUT) return;
        }
    box_x[b] = 160 + 24 * b;
    box_y[b] = PICK_H + 12 + 16 * b;
}

static void board_text(int x, int y, char *s, Pixel p)
{
    XSetForeground(dpy, board_gc, p);
    XDrawString(dpy, board_pix, board_gc, x, y, s, (int)strlen(s));
}

static void raised(int x, int y, int w, int h, int in)
{
    XSetForeground(dpy, board_gc, board_back);
    XFillRectangle(dpy, board_pix, board_gc, x, y, w, h);
    XSetLineAttributes(dpy, board_gc, 2, LineSolid, CapButt, JoinMiter);
    XSetForeground(dpy, board_gc, in ? board_dark : board_light);
    XDrawLine(dpy, board_pix, board_gc, x, y + 1, x + w, y + 1);
    XDrawLine(dpy, board_pix, board_gc, x + 1, y, x + 1, y + h);
    XSetForeground(dpy, board_gc, in ? board_light : board_dark);
    XDrawLine(dpy, board_pix, board_gc, x, y + h - 1, x + w, y + h - 1);
    XDrawLine(dpy, board_pix, board_gc, x + w - 1, y, x + w - 1, y + h);
}

static void dot(int x, int y, Pixel p)
{
    XSetForeground(dpy, board_gc, board_ink);
    XFillArc(dpy, board_pix, board_gc, x - 6, y - 6, 12, 12, 0, 360 * 64);
    XSetForeground(dpy, board_gc, p);
    XFillArc(dpy, board_pix, board_gc, x - 4, y - 4, 8, 8, 0, 360 * 64);
}

static void cable(int x0, int y0, int x1, int y1, Pixel p)
{
    XPoint q[CURVE + 1];
    float t, u, bend = x1 > x0 ? 0.5f * (x1 - x0) : 60.0f, sag = x1 > x0 ? 0.0f : 70.0f;
    int i;

    if (bend < 30.0f) bend = 30.0f;
    for (i = 0; i <= CURVE; i++) {
        t = (float)i / CURVE;
        u = 1.0f - t;
        q[i].x = (short)(u * u * u * x0 + 3.0f * u * u * t * (x0 + bend) + 3.0f * u * t * t * (x1 - bend) + t * t * t * x1);
        q[i].y = (short)(u * u * u * y0 + 3.0f * u * u * t * (y0 + sag) + 3.0f * u * t * t * (y1 + sag) + t * t * t * y1);
    }
    XSetForeground(dpy, board_gc, board_ink);
    XSetLineAttributes(dpy, board_gc, 5, LineSolid, CapRound, JoinRound);
    XDrawLines(dpy, board_pix, board_gc, q, CURVE + 1, CoordModeOrigin);
    XSetForeground(dpy, board_gc, p);
    XSetLineAttributes(dpy, board_gc, 3, LineSolid, CapRound, JoinRound);
    XDrawLines(dpy, board_pix, board_gc, q, CURVE + 1, CoordModeOrigin);
}

static void pick_place(int kind, int *x, int *y)
{
    /* The tools in four columns, then the effects. */
    int n = is_shape(kind) ? 4 * PICK_ROWS + SHAPE_OF(kind) : kind < NODE_SHAPE ? kind - 1 : NODE_SHAPE - 1 + kind - NODE_FADE;

    *x = 10 + n / PICK_ROWS * ((board_w - 20) / PICKS);
    *y = 20 + n % PICK_ROWS * PICK_LINE;
}

static void draw_bar(int b, int p, int y, char *name)
{
    int x = box_x[b], w = (int)((BAR_W - 6) * (SET(p) - par[p].low) / (par[p].high - par[p].low));

    board_text(x + 24, y + 5, name, board_ink);
    raised(x + BAR_AT, y - 6, BAR_W, 12, 1);
    raised(x + BAR_AT + w, y - 6, 8, 12, 0);
}

static void draw_box(int b)
{
    static char text[64];
    int x = box_x[b], y = box_y[b], w = box_wide(b), kind = b < NODES ? KIND_AT(b) : 0, p = P_NODE + NODE_HAS * b, k, dx, dy;
    char *name = b == BOX_VIDEO ? "Video" : b == BOX_EFFECT ? "From the panel" : b == BOX_OUT ? "Output" : text;

    if (b < NODES) sprintf(text, "%d %s", b + 1, kind_name[kind]);
    raised(x, y, w, box_high(b), 0);
    board_text(x + (b == BOX_OUT ? 14 : 8), y + (b < NODES ? 15 : 16), name, (b < NODES || b == BOX_EFFECT) && !node_need[b == BOX_EFFECT ? NODES : b] ? board_grey : board_ink);
    if (b < NODES) {
        XSetForeground(dpy, board_gc, board_dark);
        XSetLineAttributes(dpy, board_gc, 1, LineSolid, CapButt, JoinMiter);
        XDrawLine(dpy, board_pix, board_gc, x + 4, y + 19, x + w - 5, y + 19);
        for (k = 0; k < rows_of(b); k++) {
            in_dot(b, k, &dx, &dy);
            text[0] = (char)('A' + k);
            text[1] = 0;
            board_text(x + 10, dy + 5, text, board_ink);
            if (kind == NODE_MIX) draw_bar(b, LEVEL_AT(b, k), dy, "Level");
        }
        if (has_amount(kind)) draw_bar(b, p + 3, y + 28, "Amount");
        if (has_move(kind)) draw_bar(b, p + 4, y + 47, "Move");
    }
    if (b == BOX_EFFECT) board_text(x + 8, y + 33, shape_name[(int)SET(P_SHAPE)], node_need[NODES] ? board_ink : board_grey);
    if (b != BOX_OUT) {
        out_dot(b, &dx, &dy);
        dot(dx, dy, colour_of(b));
    }
    for (k = 0; k < (b == BOX_OUT ? 1 : b < NODES ? rows_of(b) : 0); k++) {
        in_dot(b, k, &dx, &dy);
        dot(dx, dy, board_back);
    }
}

static void draw_cable(int from, int b, int input)
{
    int x0, y0, x1, y1;

    if (dragging == DRAG_CABLE && moved && drag_box == b && drag_input == input) return;       /* it is in the hand */
    if (from == IN_NONE) return;
    out_dot(box_of(from), &x0, &y0);
    in_dot(b, input, &x1, &y1);
    cable(x0, y0, x1, y1, colour_of(box_of(from)));
}

static void show_board(void)
{
    if (board_pix != None && XtIsRealized(board))
        XCopyArea(dpy, board_pix, XtWindow(board), board_gc, 0, 0, board_w, board_h, 0, 0);
}

static void draw_board(void)
{
    char *say = board_says != NULL ? board_says : board_usual;
    int i, k, x, y, pass;

    if (board == NULL || !XtIsRealized(board)) return;
    if (board_pix == None || pix_w != board_w || pix_h != board_h) {
        if (board_pix != None) XFreePixmap(dpy, board_pix);
        XtVaGetValues(board, XmNdepth, &i, NULL);
        board_pix = XCreatePixmap(dpy, XtWindow(board), board_w, board_h, i);
        pix_w = board_w;
        pix_h = board_h;
    }
    if (boxes_untidy) tidy_boxes();
    for (i = 0; i <= BOX_OUT; i++) {
        if (!box_in_use(i)) box_x[i] = -1;
        else if (box_x[i] < 0) find_place(i);
        else if (dragging == DRAG_NONE) keep_inside(i);
    }
    XSetForeground(dpy, board_gc, board_back);
    XFillRectangle(dpy, board_pix, board_gc, 0, 0, board_w, board_h);
    raised(0, PICK_H, board_w, board_h - PICK_H - 20, 1);
    for (i = 1; i < KINDS; i++) {
        pick_place(i, &x, &y);
        board_text(x, y + 6, kind_name[i], board_ink);
    }
    board_text(10, board_h - 6, say, board_ink);
    /* The cables, then the boxes over them. */
    for (i = 0; i < NODES; i++) {
        if (!box_in_use(i)) continue;
        for (k = 0; k < rows_of(i); k++) draw_cable(through((int)SET(IN_AT(i, k))), i, k);
    }
    draw_cable(shown_in(), BOX_OUT, 0);
    for (pass = 0; pass < 2; pass++)            /* the one that is held lies on top */
        for (i = 0; i <= BOX_OUT; i++)
            if (box_in_use(i) && (dragging == DRAG_BOX && drag_box == i) == pass) draw_box(i);
    if (dragging == DRAG_CABLE) {
        out_dot(box_of(drag_from), &x, &y);
        cable(x, y, drag_x, drag_y, colour_of(box_of(drag_from)));
    } else if (dragging == DRAG_BACK && moved && box_in_use(drag_box)) {
        in_dot(drag_box, drag_input, &x, &y);
        k = source_at(drag_x, drag_y, 0);
        cable(drag_x, drag_y, x, y, k == IN_NONE ? board_light : colour_of(box_of(k)));
    } else if (dragging == DRAG_NEW) {
        raised(drag_x - 20, drag_y - 12, NODE_W, END_H, 0);
        board_text(drag_x - 12, drag_y + 4, kind_name[drag_kind], board_ink);
    }
    show_board();
}

static void put_node(int p, float v)
{
    set_param(p, v);
    osc_send(p);
    board_stale = 1;
}

static int near_dot(int x, int y, int dx, int dy, int reach)
{
    return abs(x - dx) <= reach && abs(y - dy) <= reach;
}

/* The box under the pointer, those drawn last first; -1 for none. */
static int box_at(int x, int y)
{
    int b;

    for (b = BOX_OUT; b >= 0; b--)
        if (box_in_use(b) && x >= box_x[b] - 4 && x < box_x[b] + box_wide(b) + 4 && y >= box_y[b] && y < box_y[b] + box_high(b)) return b;
    return -1;
}

/* The input nearest to a cable's end: a dot, or the box it was let go on. */
static int input_at(int x, int y, int *input)
{
    int b, k, dx, dy;

    for (b = BOX_OUT; b >= 0; b--) {
        if (!box_in_use(b) || b == BOX_VIDEO || b == BOX_EFFECT) continue;
        for (k = 0; k < (b == BOX_OUT ? 1 : rows_of(b)); k++) {
            in_dot(b, k, &dx, &dy);
            if (near_dot(x, y, dx, dy, 8)) {
                *input = k;
                return b;
            }
        }
    }
    b = box_at(x, y);
    if (b < 0 || b == BOX_VIDEO || b == BOX_EFFECT) return -1;
    *input = b < NODES && ins_of(KIND_AT(b)) == 2 && y > box_y[b] + 37;
    /* On a mix, its first free channel. */
    for (k = 0; b < NODES && KIND_AT(b) == NODE_MIX && k < NODE_INS; k++)
        if (through((int)SET(IN_AT(b, k))) == IN_NONE) {
            *input = k;
            break;
        }
    return b;
}

/* What comes out of the box at x, y; with only_dot, of the dot there. */
static int source_at(int x, int y, int only_dot)
{
    int b, dx, dy;

    for (b = BOX_OUT - 1; b >= 0; b--) {
        if (!box_in_use(b)) continue;
        out_dot(b, &dx, &dy);
        if (near_dot(x, y, dx, dy, 9)) return b == BOX_VIDEO ? IN_VIDEO : b == BOX_EFFECT ? IN_EFFECT : IN_NODE + b;
    }
    b = only_dot ? -1 : box_at(x, y);
    return b < 0 || b == BOX_OUT ? IN_NONE : b == BOX_VIDEO ? IN_VIDEO : b == BOX_EFFECT ? IN_EFFECT : IN_NODE + b;
}

static float out_of(int in)
{
    return in == IN_NONE ? OUT_NONE : in == IN_VIDEO ? OUT_VIDEO : in == IN_EFFECT ? OUT_EFFECT : OUT_NODE + in - IN_NODE;
}

/* While the output is "the last in use", a new node would be seen at once. */
static void hold_output(void)
{
    if ((int)SET(P_OUT) == OUT_LAST) put_node(P_OUT, out_of(shown_in()));
}

static void plug(int from, int b, int input)
{
    if (b == BOX_OUT) put_node(P_OUT, out_of(from));
    else put_node(IN_AT(b, input), (float)from);
}

/* What took it goes on with what it took. */
static void take_away(int b)
{
    int a = through((int)SET(P_NODE + NODE_HAS * b + 1)), out = shown_in(), i, k, left = 0;

    if (a == IN_NODE + b) a = IN_NONE;          /* it took only itself */
    hold_output();
    for (i = 0; i < NODES; i++) {
        if (i == b) continue;
        for (k = 0; k < NODE_INS; k++)
            if (through((int)SET(IN_AT(i, k))) == IN_NODE + b) plug(a, i, k);
        if (box_in_use(i)) left++;
    }
    put_node(P_NODE + NODE_HAS * b, (float)NODE_OFF);
    if (left == 0) put_node(P_OUT, (float)OUT_LAST);    /* o2fx without nodes */
    else if (out == IN_NODE + b) plug(a, BOX_OUT, 0);
}

static void drop_kind(int kind, int x, int y)
{
    int b, i, p;

    if (y < PICK_H) return;
    b = box_at(x, y);
    if (b >= 0 && b < NODES) {                  /* onto a node: that becomes one */
        for (i = ins_of(KIND_AT(b)); i < NODE_INS; i++) plug(IN_NONE, b, i);    /* what was there was not seen */
        put_node(P_NODE + NODE_HAS * b, (float)kind);
        board_learn(P_NODE + NODE_HAS * b);
        return;
    }
    for (i = 0; i < NODES && box_in_use(i); i++) ;
    if (i == NODES) {
        board_says = "All eight nodes are in use. Drop it on one to change that, or take one away with the right button.";
        return;
    }
    hold_output();
    p = P_NODE + NODE_HAS * i;
    /* What still takes this number, since it was put out of use, goes on with what it saw. */
    for (b = 0; b < NODES; b++)
        for (x = 0; x < NODE_INS && b != i; x++)
            if ((int)SET(IN_AT(b, x)) == IN_NODE + i) plug(through(IN_NODE + i), b, x);
    for (x = 0; x < NODE_INS; x++) {            /* it comes with no cables */
        plug(IN_NONE, i, x);
        put_node(LEVEL_AT(i, x), 1.0f);
    }
    put_node(p + 3, par[p + 3].start);
    put_node(p + 4, par[p + 4].start);
    put_node(p, (float)kind);
    board_learn(p);
    box_x[i] = drag_x - 20;
    box_y[i] = y - 12;
    keep_inside(i);
}

static void move_bar(int x)
{
    float v = (x - box_x[drag_box] - BAR_AT - 4) / (float)(BAR_W - 6);

    v = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
    put_node(drag_param, par[drag_param].low + v * (par[drag_param].high - par[drag_param].low));
    learn_from(drag_param);
}

static void board_down(int x, int y, int button)
{
    int b, k, dx, dy;

    if (dragging != DRAG_NONE) return;
    keep_look(-1, 0);           /* if it changes something, Undo knows */
    board_says = NULL;
    board_stale = 1;
    drag_x = grab_x = x;
    drag_y = grab_y = y;
    moved = 0;
    if (y < PICK_H) {
        for (k = 1; k < KINDS && button == Button1; k++) {
            pick_place(k, &dx, &dy);
            if (x >= dx - 4 && x < dx - 4 + (board_w - 20) / PICKS && y >= dy - PICK_LINE / 2 && y < dy + PICK_LINE / 2 + 1) {
                dragging = DRAG_NEW;
                drag_kind = k;
                drag_box = -1;
                return;
            }
        }
        return;
    }
    if (button == Button3) {
        b = box_at(x, y);
        if (b >= 0 && b < NODES) take_away(b);
        return;
    }
    if (button != Button1) return;
    for (b = BOX_OUT; b >= 0; b--) {
        if (!box_in_use(b) || b == BOX_OUT) continue;
        out_dot(b, &dx, &dy);
        if (near_dot(x, y, dx, dy, 9)) {
            dragging = DRAG_CABLE;
            drag_from = b == BOX_VIDEO ? IN_VIDEO : b == BOX_EFFECT ? IN_EFFECT : IN_NODE + b;
            drag_box = -1;
            return;
        }
    }
    b = input_at(x, y, &k);
    if (b >= 0) {
        in_dot(b, k, &dx, &dy);
        if (near_dot(x, y, dx, dy, 9)) {        /* its end comes off */
            dragging = DRAG_CABLE;
            drag_from = b == BOX_OUT ? shown_in() : through((int)SET(IN_AT(b, k)));
            if (drag_from == IN_NONE) {
                dragging = DRAG_BACK;           /* or a new one starts here */
            }
            drag_box = b;
            drag_input = k;
            return;
        }
    }
    if ((b = box_at(x, y)) < 0) return;
    drag_box = b;
    if (b < NODES && x >= box_x[b] + BAR_AT && x < box_x[b] + BAR_AT + BAR_W && y >= box_y[b] + 20) {
        k = KIND_AT(b) == NODE_MIX ? (y - box_y[b] - 28 + ROW / 2) / ROW : y >= box_y[b] + 38;
        if (KIND_AT(b) == NODE_MIX ? k >= 0 && k < rows_of(b) : k ? has_move(KIND_AT(b)) : has_amount(KIND_AT(b))) {
            dragging = DRAG_BAR;
            drag_param = KIND_AT(b) == NODE_MIX ? LEVEL_AT(b, k) : P_NODE + NODE_HAS * b + 3 + k;
            move_bar(x);
            return;
        }
    }
    dragging = DRAG_BOX;
    grab_x = x - box_x[b];
    grab_y = y - box_y[b];
}

static void board_move(int x, int y)
{
    if (dragging == DRAG_NONE) return;
    if (abs(x - drag_x) + abs(y - drag_y) > 0) moved = 1;
    drag_x = x;
    drag_y = y;
    board_stale = 1;
    if (dragging == DRAG_BAR) move_bar(x);
    if (dragging == DRAG_BOX) {
        box_x[drag_box] = x - grab_x;
        box_y[drag_box] = y - grab_y;
        board_says = y < PICK_H && drag_box < NODES ? "Let go here to take it away." : NULL;
    }
}

static void board_up(int x, int y)
{
    int was = dragging, b, i, k;

    if (was == DRAG_NONE) return;
    board_move(x, y);
    dragging = DRAG_NONE;
    board_says = NULL;
    if (!box_in_use(drag_box < 0 ? BOX_OUT : drag_box)) return;         /* OSC may have taken it away */
    if (was == DRAG_BAR) board_learn(drag_param);
    if (!moved) {               /* a click is for Learn */
        if (was == DRAG_BOX && drag_box < NODES) board_learn(P_NODE + NODE_HAS * drag_box);
        else if (drag_box == BOX_OUT) board_learn(P_OUT);
        else if (was == DRAG_BOX && drag_box == BOX_EFFECT)
            board_says = "This is the effect that Into the nodes says on the main panel, with Size, Speed and the rest from there. Change it there.";
        else if ((was == DRAG_CABLE || was == DRAG_BACK) && drag_box >= 0) board_learn(IN_AT(drag_box, drag_input));
        if (was == DRAG_BACK && !learning) board_says = "Nothing is plugged in here. Pull a cable from it to the box it should take, such as Video.";
        return;
    }
    switch (was) {
    case DRAG_NEW:
        drop_kind(drag_kind, x, y);
        break;
    case DRAG_BOX:
        if (y < PICK_H && drag_box < NODES) take_away(drag_box);
        else keep_inside(drag_box);
        break;
    case DRAG_BACK:
        k = source_at(x, y, 0);
        if (k == IN_NODE + drag_box && source_at(x, y, 1) != k) break;          /* let go on the box it came from */
        if (k == IN_NONE) {
            if (box_at(x, y) == BOX_OUT) board_says = "Nothing comes out of Output. Pull this one to Video, or to another box.";
            break;
        }
        plug(k, drag_box, drag_input);
        board_learn(drag_box == BOX_OUT ? P_OUT : IN_AT(drag_box, drag_input));
        break;
    case DRAG_CABLE:
        k = source_at(x, y, 1);
        b = box_at(x, y);
        if (b == BOX_VIDEO || b == BOX_EFFECT) k = source_at(x, y, 0);
        if (k != IN_NONE && drag_box >= 0) {    /* its other end stays: it takes that now */
            plug(k, drag_box, drag_input);
            board_learn(drag_box == BOX_OUT ? P_OUT : IN_AT(drag_box, drag_input));
            break;
        }
        if (b == BOX_VIDEO || b == BOX_EFFECT) {
            /* These only give: so they go into the node it was pulled from. */
            b = box_of(drag_from);
            if (b >= NODES || !box_in_use(b)) {
                board_says = "Video and the effect have no input. Pull a cable from them to another box.";
                break;
            }
            for (i = 0; i < rows_of(b) - 1 && through((int)SET(IN_AT(b, i))) != IN_NONE; i++) ;
            if (through((int)SET(IN_AT(b, i))) != IN_NONE) i = 0;
            plug(k, b, i);
            board_learn(IN_AT(b, i));
            break;
        }
        b = input_at(x, y, &k);
        if (b == drag_box && b >= 0 && k == drag_input) break;
        if (b >= 0) plug(drag_from, b, k);
        else if (drag_box < 0) break;
        if (drag_box >= 0) plug(IN_NONE, drag_box, drag_input);         /* that end was pulled out */
        if (b >= 0) board_learn(b == BOX_OUT ? P_OUT : IN_AT(b, k));
        break;
    }
}

static void on_board(Widget w, XtPointer which, XEvent *e, Boolean *more)
{
    (void)w;
    (void)which;
    (void)more;
    if (e->type == ButtonPress) board_down(e->xbutton.x, e->xbutton.y, e->xbutton.button);
    else if (e->type == MotionNotify) board_move(e->xmotion.x, e->xmotion.y);
    else if (e->type == ButtonRelease && e->xbutton.button == Button1 && dragging != DRAG_NONE) board_up(e->xbutton.x, e->xbutton.y);
}

static void on_board_shown(Widget w, XtPointer which, XtPointer call)
{
    (void)w;
    (void)which;
    (void)call;
    if (board_pix == None) board_stale = 1;
    else show_board();
}

static void on_board_size(Widget w, XtPointer which, XtPointer call)
{
    Dimension wide, high;

    (void)which;
    (void)call;
    XtVaGetValues(w, XmNwidth, &wide, XmNheight, &high, NULL);
    if (wide < 100 || high < 100) return;
    board_w = wide;
    board_h = high;
    board_stale = 1;
}

static void make_board(Widget column)
{
    static char *colour[CABLES] = { "gold", "tomato", "DeepSkyBlue", "LimeGreen", "orchid", "orange", "turquoise", "SlateBlue1", "tan", "white" };
    static char *font[] = { "-*-helvetica-medium-r-normal--12-*-*-*-*-*-iso8859-1", "-*-helvetica-medium-r-normal--12-*", "fixed" };
    XColor c, exact;
    Colormap map;
    int i;

    board = XtVaCreateManagedWidget("board", xmDrawingAreaWidgetClass, column, XmNwidth, BOARD_W, XmNheight, BOARD_H,
                                    XmNmarginWidth, 0, XmNmarginHeight, 0, XmNresizePolicy, XmRESIZE_NONE, NULL);
    place(board, NULL, 0, 100);
    XtVaSetValues(board, XmNbottomAttachment, XmATTACH_FORM, NULL);
    XtVaGetValues(column, XmNbackground, &board_back, XmNforeground, &board_ink, XmNtopShadowColor, &board_light,
                  XmNbottomShadowColor, &board_dark, XmNcolormap, &map, NULL);
    XtVaSetValues(board, XmNbackground, board_back, NULL);
    board_grey = XAllocNamedColor(dpy, map, "gray45", &c, &exact) ? c.pixel : board_dark;
    for (i = 0; i < CABLES; i++) board_cable[i] = XAllocNamedColor(dpy, map, colour[i], &c, &exact) ? c.pixel : board_light;
    for (i = 0; i < 3 && board_font == NULL; i++) board_font = XLoadQueryFont(dpy, font[i]);
    XtAddCallback(board, XmNexposeCallback, on_board_shown, NULL);
    XtAddCallback(board, XmNresizeCallback, on_board_size, NULL);
    XtAddEventHandler(board, ButtonPressMask | ButtonReleaseMask | ButtonMotionMask, False, on_board, NULL);
}

static void on_tidy(Widget w, XtPointer which, XtPointer call)
{
    (void)w;
    (void)which;
    (void)call;
    keep_look(-1, 0);
    boxes_untidy = board_stale = 1;
}

/* What the picture goes through, for the panel. */
static void nodes_text(char *t)
{
    int i, k, n = 0, shown = shown_in() != IN_EFFECT;

    *t = 0;
    for (i = 0; i < NODES; i++) {
        if (shown && i >= node_count) break;
        k = shown ? node_order[i] : i;
        if (KIND_AT(k) == NODE_OFF) continue;
        t += sprintf(t, "%s%s", n++ ? " > " : "", kind_name[KIND_AT(k)]);
    }
    if (n == 0) strcpy(t, shown_in() == IN_VIDEO ? "the video goes straight out" : shown_in() == IN_NONE ? "nothing goes to the output" : "none in use");
}

/* On the panel: whether the nodes are on the output, and which. */
static void show_nodes(void)
{
    static char was[256] = "?";
    static int on_was = -1, feed_was = -1, need_was = -1, shape_was = -1;
    char text[256];
    int i, needed = 0, on = shown_in() != IN_EFFECT, feeds = on && node_need[NODES];
    XmString s;

    for (i = 0; i < NODES; i++) needed |= node_need[i] << i;
    needed |= (node_need[NODES] != 0) << NODES;
    if (needed != need_was || (int)SET(P_SHAPE) != shape_was) board_stale = 1;
    shape_was = (int)SET(P_SHAPE);
    need_was = needed;
    strcpy(text, "Nodes: ");
    nodes_text(text + 7);
    if (strcmp(text, was) != 0) {
        strcpy(was, text);
        s = XmStringCreateLocalized(text);
        XtVaSetValues(nodes_label, XmNlabelString, s, NULL);
        XmStringFree(s);
        board_stale = 1;
    }
    if (on != on_was) {
        on_was = nodes_on = on;
        par[P_SHAPE].stale = board_stale = 1;
    }
    if (feeds != feed_was) {
        feed_was = feeds;
        XtSetSensitive(feed_menu, feeds);
    }
}

/* Whether what is seen is no longer what the preset has. */
static int preset_changed(void)
{
    int i;

    for (i = 0; i < PARAMS; i++)
        if (!SETUP(i) && !(i == P_GLIDE && ON(P_AUTO)) && fabs(SET(i) - preset[preset_on][i]) > 0.001 * (par[i].high - par[i].low)) return 1;
    return 0;
}

/* The numbers: which ten, which are empty, and which one is in use. */
static void show_presets(void)
{
    static int bank_was = -1, on_was = -1, used_was = -1;
    static char was[200] = "?";
    static Pixel plain, pressed, ink, grey;
    static double looked = 0.0;
    char text[400];
    XmString s;
    int i, used = 0, n;

    if (now() - looked < 0.1) return;
    looked = now();
    if (plain == pressed) XtVaGetValues(preset_button[0], XmNbackground, &plain, XmNarmColor, &pressed, XmNforeground, &ink, XmNbottomShadowColor, &grey, NULL);
    if (preset_on != on_was && preset_on >= 0 && !XmToggleButtonGetState(store_button)) bank = preset_on / BANK;
    for (i = 0; i < BANK; i++) used |= (preset_used[bank * BANK + i] != 0) << i;
    if (bank != bank_was || preset_on != on_was || used != used_was) {
        for (i = 0; i < BANK; i++) {
            n = bank * BANK + i;
            if (bank != bank_was) {
                sprintf(text, "%2d", n + 1);
                s = XmStringCreateLocalized(text);
                XtVaSetValues(preset_button[i], XmNlabelString, s, NULL);
                XmStringFree(s);
            }
            XtVaSetValues(preset_button[i], XmNbackground, n == preset_on ? pressed : plain, XmNforeground, preset_used[n] ? ink : grey, NULL);
        }
        bank_was = bank;
        on_was = preset_on;
        used_was = used;
    }
    if (preset_on < 0) {
        strcpy(text, "No preset");
    } else {
        i = sprintf(text, "%d: ", preset_on + 1);
        if (preset_name[preset_on][0]) strcpy(text + i, preset_name[preset_on]);
        else write_preset(text + i, preset_on);
        text[90] = 0;
        if (preset_changed()) strcat(text, "  (changed)");
    }
    if (strcmp(text, was) != 0) {
        strcpy(was, text);
        s = XmStringCreateLocalized(text);
        XtVaSetValues(now_label, XmNlabelString, s, NULL);
        XmStringFree(s);
    }
    if (name_stale) XmTextFieldSetString(name_field, name_now);
    name_stale = 0;
}


#define EXAMPLES 4
static char *example_name[EXAMPLES] = { "Tunnel", "Temple", "Two worlds", "Box of mirrors" };
static char *example_help[EXAMPLES] = {
    "The effect on the panel, fed back into itself.\nTry Electropaint, City or Vmesh there.",
    "The City folded into four, with a glow of its own.",
    "Wormhole and Vmesh in one picture.",
    "The video folded, then on the sides of a cube, over\na slow and soft copy of itself."
};

/* Set the nodes up as an example has them, -1 for none. */
static void set_nodes(int n)
{
    static struct { int n, node, kind, a, b; float amount, move; } set[] = {
        { 0, 0, NODE_FEEDBACK, IN_EFFECT, 0, 0.88f, 0.5f },
        { 1, 0, NODE_SHAPE + CITY, IN_VIDEO, 0, 0.5f, 0.0f }, { 1, 1, NODE_FOLD, IN_NODE, 0, 0.5f, 0.0f },
        { 1, 2, NODE_BLUR, IN_NODE + 1, 0, 0.6f, 0.0f }, { 1, 3, NODE_SCREEN, IN_NODE + 1, IN_NODE + 2, 0.7f, 0.0f },
        { 2, 0, NODE_SHAPE + WORMHOLE, IN_VIDEO, 0, 0.5f, 0.0f }, { 2, 1, NODE_SHAPE + NET, IN_VIDEO, 0, 0.5f, 0.0f },
        { 2, 2, NODE_SCREEN, IN_NODE, IN_NODE + 1, 1.0f, 0.0f },
        { 3, 0, NODE_FOLD, IN_VIDEO, 0, 0.75f, 0.0f }, { 3, 1, NODE_BLUR, IN_NODE, 0, 1.0f, 0.0f },
        { 3, 2, NODE_COLOUR, IN_NODE + 1, 0, 0.6f, -0.75f }, { 3, 3, NODE_SHAPE + CUBE, IN_NODE, 0, 0.5f, 0.0f },
        { 3, 4, NODE_SCREEN, IN_NODE + 3, IN_NODE + 2, 0.6f, 0.0f }
    };
    int i, p;

    for (i = P_NODE; i < P_FINE; i++) set_param(i, par[i].start);
    for (i = 0; i < (int)(sizeof set / sizeof set[0]); i++) {
        if (set[i].n != n) continue;
        p = P_NODE + NODE_HAS * set[i].node;
        set_param(p, (float)set[i].kind);
        set_param(p + 1, (float)set[i].a);
        set_param(p + 2, (float)set[i].b);
        set_param(p + 3, set[i].amount);
        set_param(p + 4, set[i].move);
    }
    for (i = P_NODE; i < P_FINE; i++) osc_send(i);
    boxes_untidy = board_stale = 1;
}

static void on_example(Widget w, XtPointer which, XtPointer call)
{
    (void)w;
    (void)call;
    keep_look(-1, 0);
    set_nodes(*(int *)which);
}

static void on_nodes(Widget w, XtPointer which, XtPointer call)
{
    static int number[EXAMPLES + 1];
    Widget b, column, row;
    int i;

    (void)w;
    (void)which;
    (void)call;
    if (nodes_box == NULL) {
        nodes_box = XmCreateFormDialog(top, "nodes", NULL, 0);
        XtVaSetValues(nodes_box, XmNautoUnmanage, False, XmNhorizontalSpacing, 6, XmNverticalSpacing, 6, NULL);
        XtVaSetValues(XtParent(nodes_box), XmNtitle, "o2fx nodes", XmNdeleteResponse, XmUNMAP, NULL);
        row = XtVaCreateManagedWidget("examples", xmRowColumnWidgetClass, nodes_box, XmNorientation, XmHORIZONTAL,
                                      XmNleftAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, NULL);
        for (i = 0; i <= EXAMPLES; i++) {
            number[i] = i < EXAMPLES ? i : -1;
            b = make(xmPushButtonWidgetClass, row, "example", i < EXAMPLES ? example_name[i] : "Clear");
            XtAddCallback(b, XmNactivateCallback, on_example, (XtPointer)&number[i]);
            tip_for(b, i < EXAMPLES ? example_name[i] : "Clear", i < EXAMPLES ? example_help[i] : "Takes every node away.", NULL);
        }
        b = make(xmPushButtonWidgetClass, row, "tidy", "Tidy");
        XtAddCallback(b, XmNactivateCallback, on_tidy, NULL);
        tip_for(b, "Tidy", "Puts the boxes in columns, from left to right.", NULL);
        par[P_FINE].w = make(xmToggleButtonWidgetClass, row, "switch", par[P_FINE].label);
        XtAddCallback(par[P_FINE].w, XmNvalueChangedCallback, on_switch, (XtPointer)&par[P_FINE]);
        par[P_FINE].stale = 1;
        b = make(xmPushButtonWidgetClass, nodes_box, "close", "Close");
        XtVaSetValues(b, XmNrightAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, NULL);
        XtAddCallback(b, XmNactivateCallback, on_nodes_close, NULL);
        column = make_frame(nodes_box, "Nodes", "Nodes", 0, 100, NULL);
        XtVaSetValues(XtParent(column), XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, row, NULL);
        make_board(column);
        show_values();
    }
    XtManageChild(nodes_box);
    if (board_gc == NULL) {
        board_gc = XCreateGC(dpy, XtWindow(board), 0, NULL);
        XSetGraphicsExposures(dpy, board_gc, False);
        if (board_font != NULL) XSetFont(dpy, board_gc, board_font->fid);
    }
    board_stale = 1;
    XMapRaised(dpy, XtWindow(XtParent(nodes_box)));
}

/* What is set once and then left alone. */
static void on_setup(Widget w, XtPointer which, XtPointer call)
{
    Widget b, column;

    (void)w;
    (void)which;
    (void)call;
    if (setup_box == NULL) {
        setup_box = XmCreateFormDialog(top, "setup", NULL, 0);
        XtVaSetValues(setup_box, XmNautoUnmanage, True, XmNhorizontalSpacing, 6, XmNverticalSpacing, 6, XmNwidth, 380, NULL);
        XtVaSetValues(XtParent(setup_box), XmNtitle, "o2fx setup", XmNdeleteResponse, XmUNMAP, NULL);
        column = make_frame(setup_box, "Input", "Input", 0, 100, NULL);
        b = make_control(column, P_HD, NULL, NULL);
        make_control(column, P_CROP, NULL, b);
        b = make_control(column, P_SMOOTH, b, NULL);
        make_control(column, P_SWAP, NULL, b);
        column = make_frame(setup_box, "Output", "Output", 0, 100, XtParent(column));
        b = make_control(column, P_HD_OUT, NULL, NULL);
        make_control(column, P_SHOWN, NULL, b);
        b = make_control(column, P_PREVIEW, b, NULL);
        XtSetSensitive(par[P_SHOWN].w, hidden);         /* else the window is the output */
        XtSetSensitive(par[P_PREVIEW].w, hidden);
        b = make(xmPushButtonWidgetClass, setup_box, "close", "Close");
        XtVaSetValues(b, XmNrightAttachment, XmATTACH_FORM, XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, XtParent(column),
                      XmNbottomAttachment, XmATTACH_FORM, NULL);
        show_values();
    }
    XtManageChild(setup_box);
    XMapRaised(dpy, XtWindow(XtParent(setup_box)));
}

/* A menu of the first `count` effects, the nodes after the last of them. */
static Widget make_effects(Widget column, Widget above, char *label, int count, XtCallbackProc told_to)
{
    static struct pick picks[SHAPES + 1];
    Widget menu = XmCreatePulldownMenu(column, "shapes", NULL, 0), w, b;
    XmString s = XmStringCreateLocalized(label);
    int i;

    for (i = 0; i < count; i++) {
        picks[i].p = P_SHAPE;
        picks[i].i = i;
        b = make(xmPushButtonWidgetClass, menu, "shape", i < SHAPES ? shape_name[i] : "Nodes");
        XtAddCallback(b, XmNactivateCallback, told_to, (XtPointer)&picks[i]);
    }
    w = XtVaCreateManagedWidget("choice", xmRowColumnWidgetClass, column, XmNrowColumnType, XmMENU_OPTION,
                                XmNsubMenuId, menu, XmNlabelString, s, NULL);
    XmStringFree(s);
    place(w, above, 0, 100);
    return w;
}

/* A row of buttons over `under`. */
static Widget make_row(Widget parent, Widget under)
{
    return XtVaCreateManagedWidget("presets", xmRowColumnWidgetClass, parent, XmNorientation, XmHORIZONTAL,
                                   XmNleftAttachment, XmATTACH_FORM, XmNbottomAttachment, under == NULL ? XmATTACH_FORM : XmATTACH_WIDGET,
                                   XmNbottomWidget, under, NULL);
}

static Widget make_button(Widget row, char *text, XtCallbackProc told_to, char *help, char *osc)
{
    Widget b = make(xmPushButtonWidgetClass, row, "button", text);

    XtAddCallback(b, XmNactivateCallback, told_to, NULL);
    tip_for(b, text, help, osc);
    return b;
}
static void open_panel(int *argc, char **argv)
{
    static int number[BANK], back = -1, on = 1;
    static String fallback[] = {
        "*sgiMode: True",
        "*useSchemes: all",
        "*frame.marginWidth: 6",
        "*frame.marginHeight: 6",
        "*presets.packing: PACK_TIGHT",
        "*helptext.fontList: fixed",
        NULL
    };
    Widget form, words, side[2], frame = NULL, column = NULL, row, b, above = NULL, beside = NULL, last, bar, live, windows, ending;
    Position x;
    Dimension wide, high, wide2, end;
    char *group = "", text[8];
    Pixel ground;
    int i, half = 0;

    top = XtAppInitialize(&app, "O2fx", NULL, 0, argc, argv, fallback, NULL, 0);
    dpy = XtDisplay(top);
    XtVaSetValues(top, XmNtitle, "o2fx", XmNdeleteResponse, XmDO_NOTHING, NULL);
    XmAddWMProtocolCallback(top, XmInternAtom(dpy, "WM_DELETE_WINDOW", False), on_quit, NULL);

    form = XtVaCreateManagedWidget("form", xmFormWidgetClass, top, XmNhorizontalSpacing, 6, XmNverticalSpacing, 6, NULL);
    status_area = XtVaCreateManagedWidget("status", xmDrawingAreaWidgetClass, form, XmNheight, 24,
                                          XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM,
                                          XmNbottomAttachment, XmATTACH_FORM, NULL);
    XtAddCallback(status_area, XmNexposeCallback, on_status, NULL);
    tip_for_group(status_area, "Status");
    XtVaGetValues(form, XmNbackground, &ground, NULL);
    XtVaSetValues(status_area, XmNbackground, ground, NULL);
    /* The windows, and Quit well away from what is played. */
    bar = XtVaCreateManagedWidget("words", xmFormWidgetClass, form, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM,
                                  XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, status_area, NULL);
    row = windows = make_row(bar, NULL);
    make_button(row, "Modulation", on_patch, "Opens the modulation window: LFOs, the beat, a sequencer and\nthe sound can move any slider by themselves.", NULL);
    make_button(row, "Nodes", on_nodes, "Opens the nodes: boxes and cables that mix, fold and feed\nback the video and several effects.", NULL);
    make_button(row, "Setup", on_setup, "What is set once: HD, and how the video is taken in.\nPresets leave it alone.", NULL);
    make_button(row, "Prev input", on_input_before, "Goes back to the video source before this one.", "/input/prev");
    make_button(row, "Next input", on_input, "Goes to the next video source of the machine.", "/input/next");
    make_button(row, "Help", on_help, "The presets, the keys, the effects and the OSC addresses.\nFor one control, press Shift-F1 and click on it.", NULL);
    tips_button = make(xmToggleButtonWidgetClass, row, "tips", "Tips");
    XtVaSetValues(tips_button, XmNset, True, NULL);
    tip_for(tips_button, "Tips", "Shows tips like this one when the pointer rests on a control.\nShift-F1 and a click tell more, with this on or off.", NULL);
    ending = make_button(bar, "Quit", on_quit, "Ends o2fx. It asks first.", NULL);
    XtVaSetValues(ending, XmNrightAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, XmNbottomOffset, 3, NULL);

    /* What is played: large, and by itself. */
    live = XtVaCreateManagedWidget("words", xmFormWidgetClass, form, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM,
                                   XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, bar, NULL);
    row = make_row(live, NULL);
    b = beat_button = make(xmPushButtonWidgetClass, row, "beat", "Beat");
    XtVaSetValues(b, XmNmarginWidth, 34, NULL);
    XtAddCallback(b, XmNarmCallback, on_beat, NULL);    /* as it goes down */
    tip_for(b, "Beat", "Gives a beat by hand. The beat from the sound waits\nfour seconds after it. The button lights with every beat.\nKey: the space bar.", "/beat");
    par[P_BLACK].w = make(xmToggleButtonWidgetClass, row, "switch", par[P_BLACK].label);
    XtAddCallback(par[P_BLACK].w, XmNvalueChangedCallback, on_switch, (XtPointer)&par[P_BLACK]);
    b = make_button(row, "Undo", on_undo, "Goes back to before the last preset, Reset, Store or change\nin the nodes, up to 12 times. Key: Z.", "/undo");
    now_label = make(xmLabelWidgetClass, live, "now", " ");
    XtVaSetValues(now_label, XmNalignment, XmALIGNMENT_BEGINNING, XmNrecomputeSize, False, XmNleftAttachment, XmATTACH_WIDGET, XmNleftWidget, row,
                  XmNleftOffset, 16, XmNrightAttachment, XmATTACH_FORM, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, NULL);
    tip_for(now_label, "Preset in use", "The preset you see, and whether you have changed it since.", NULL);

    row = make_row(form, live);
    b = make(xmPushButtonWidgetClass, row, "bank", "<");
    XtAddCallback(b, XmNactivateCallback, on_bank, (XtPointer)&back);
    tip_for(b, "Ten others", "The ten presets before these. Key: [", NULL);
    for (i = 0; i < BANK; i++) {
        number[i] = i;
        sprintf(text, "%2d", i + 1);
        b = preset_button[i] = make(xmPushButtonWidgetClass, row, "preset", text);
        XtAddCallback(b, XmNactivateCallback, on_preset, (XtPointer)&number[i]);
        tip_for(b, NULL, NULL, NULL);
        told[tolds - 1].preset = i;
    }
    b = make(xmPushButtonWidgetClass, row, "bank", ">");
    XtAddCallback(b, XmNactivateCallback, on_bank, (XtPointer)&on);
    tip_for(b, "Ten others", "The ten presets after these. Key: ]", NULL);
    store_button = make(xmToggleButtonWidgetClass, row, "store", "Store");
    XtAddCallback(store_button, XmNvalueChangedCallback, on_either, (XtPointer)&original_button);
    tip_for(store_button, "Store", "Tick this, then press a number to keep what you see now there,\nwith the name in Preset name. Undo brings back what it had.", "/preset/store N");
    original_button = make(xmToggleButtonWidgetClass, row, "original", "Original");
    XtAddCallback(original_button, XmNvalueChangedCallback, on_either, (XtPointer)&store_button);
    tip_for(original_button, "Original", "Tick this, then press a number to get back the preset\nthat came with o2fx. 11 to 40 become empty.", "/preset/original N");
    last = make_button(row, "Reset", on_reset, "Puts every control back to where it starts. The presets\nstay as they are, and Undo brings back what you had.", NULL);

    words = XtVaCreateManagedWidget("words", xmFormWidgetClass, form, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM,
                                    XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, row, NULL);
    for (i = 0; i < 2; i++) {
        /* Each in a form of its own, for its tip. */
        b = XtVaCreateManagedWidget("text", xmFormWidgetClass, words, NULL);
        place(b, NULL, i * 50, 50 + i * 50);
        beside = make(xmLabelWidgetClass, b, "name", i == 0 ? "Preset name" : "Title");
        XtVaSetValues(beside, XmNleftAttachment, XmATTACH_FORM, XmNleftOffset, i * 8, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, NULL);
        above = XtVaCreateManagedWidget("field", xmTextFieldWidgetClass, b, XmNmaxLength, i == 0 ? NAME : TITLE, XmNleftAttachment, XmATTACH_WIDGET,
                                        XmNleftWidget, beside, XmNleftOffset, 6, XmNrightAttachment, XmATTACH_FORM, NULL);
        XtAddCallback(above, XmNactivateCallback, i == 0 ? on_name : on_title, NULL);
        if (i == 0) name_field = above;
        else title_field = above;
        if (i == 0) tip_for(b, "Preset name", "Type a name and press Return: the preset in use gets it.\nOr type it, tick Store and press a number.", "/preset/name TEXT");
        else tip_for(b, "Title", "The words of Chrome titles. Press Return to use them.\n| starts a new line. Presets keep them.", "/title TEXT");
    }
    above = beside = NULL;

    for (i = 0; i < 2; i++)
        side[i] = XtVaCreateManagedWidget("side", xmFormWidgetClass, form, XmNverticalSpacing, 6, XmNtopAttachment, XmATTACH_FORM,
                                          XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, words,
                                          XmNleftAttachment, XmATTACH_POSITION, XmNleftPosition, i * 50,
                                          XmNrightAttachment, XmATTACH_POSITION, XmNrightPosition, 50 + i * 50, NULL);
    for (i = 0; i < P_PANEL; i++) {
        if ((i >= P_SMOOTH && i <= P_PREVIEW) || i == P_BLACK) continue;        /* they are elsewhere */
        if (strcmp(group, par[i].group) != 0) {
            group = par[i].group;
            if (strcmp(group, "Trails") == 0) {
                half = 1;
                frame = NULL;
            }
            b = frame;
            frame = XtVaCreateManagedWidget("frame", xmFrameWidgetClass, side[half], NULL);
            place(frame, b, 0, 100);
            tip_for_group(frame, group);
            above = beside = NULL;
            b = make(xmLabelWidgetClass, frame, "title", group);
            XtVaSetValues(b, XmNchildType, XmFRAME_TITLE_CHILD, NULL);
            column = XtVaCreateManagedWidget("column", xmFormWidgetClass, frame, XmNverticalSpacing, 3, NULL);
        }
        if (i == P_SHAPE) {
            above = par[i].w = make_effects(column, NULL, par[i].label, SHAPES + 1, on_effect);
            nodes_label = make(xmLabelWidgetClass, column, "nodes", " ");
            XtVaSetValues(nodes_label, XmNalignment, XmALIGNMENT_BEGINNING, XmNrecomputeSize, False, NULL);
            place(nodes_label, above, 0, 100);
            tip_for(nodes_label, "Nodes", "The nodes there are, from the video to the output.\nThe Nodes button at the bottom opens them.", "/node/out");
            above = feed_menu = make_effects(column, nodes_label, "Into the nodes", SHAPES, on_choice);
            tip_for(feed_menu, "Into the nodes", "The effect in the box From the panel of the Nodes window. It has\nthe Size, Speed and Amount below. Grey while no node takes it.", "/shape/type");
            par[i].stale = 1;
            continue;
        }
        /* Switches go two in a row. */
        if (par[i].kind != SWITCH) beside = NULL;
        b = make_control(column, i, above, beside);
        if (beside == NULL) above = b;
        beside = par[i].kind == SWITCH && beside == NULL ? b : NULL;
    }
    show_values();
    XtRealizeWidget(top);
    /* No smaller than all of it, but the sliders may be shorter. */
    XtVaGetValues(windows, XmNwidth, &wide2, NULL);
    XtVaGetValues(ending, XmNwidth, &end, NULL);
    XtVaGetValues(last, XmNx, &x, XmNwidth, &wide, NULL);
    if ((int)wide2 + (int)end + 12 > (int)x + (int)wide) wide = (Dimension)((int)wide2 + (int)end + 12 - (int)x);
    XtVaGetValues(top, XmNheight, &high, NULL);
    XtVaSetValues(top, XmNminWidth, (int)x + (int)wide + 12, XmNminHeight, (int)high, NULL);
}

/* ---------------------------------------------------------------- video */

static void set_control(int control, int value, const char *name)
{
    VLControlValue v;

    v.intVal = value;
    if (vlSetControl(svr, path, drn, control, &v) < 0) die_vl(name);
}

static void open_video(void)
{
    VLControlValue v;
    DMparams *spec;

    svr = vlOpenVideo("");
    if (svr == NULL) die("vlOpenVideo failed: is there a video board?");
    src = vlGetNode(svr, VL_SRC, VL_VIDEO, node);
    if (src == -1) die_vl("video source");
    drn = vlGetNode(svr, VL_DRN, VL_MEM, VL_ANY);
    if (drn == -1) die_vl("memory drain");
    path = vlCreatePath(svr, VL_ANY, src, drn);
    if (path == -1) die_vl("vlCreatePath");
    if (vlSetupPaths(svr, &path, 1, VL_SHARE, VL_SHARE) < 0) die_vl("vlSetupPaths");

    /* Each field as it comes: 60 pictures a second. */
    set_control(VL_CAP_TYPE, VL_CAPTURE_FIELDS, "VL_CAP_TYPE");
    set_control(VL_FORMAT, VL_FORMAT_RGB, "VL_FORMAT");
    set_control(VL_PACKING, VL_PACKING_ABGR_8, "VL_PACKING");
    set_control(VL_LAYOUT, VL_LAYOUT_LINEAR, "VL_LAYOUT");
    if (vlGetControl(svr, path, drn, VL_SIZE, &v) < 0) die_vl("VL_SIZE");
    vid_w = v.xyVal.x;
    vid_h = v.xyVal.y;

    if (dmParamsCreate(&spec) != DM_SUCCESS || dmBufferSetPoolDefaults(spec, 0, 0, DM_FALSE, DM_TRUE) != DM_SUCCESS)
        die_dm("pool format");
    if (vlDMPoolGetParams(svr, path, drn, spec) < 0) die_vl("vlDMPoolGetParams");
    if (dmParamsSetInt(spec, DM_BUFFER_COUNT, dmParamsGetInt(spec, DM_BUFFER_COUNT) + SPARE_BUFFERS) != DM_SUCCESS)
        die_dm("buffer count");
    if (dmBufferCreatePool(spec, &pool) != DM_SUCCESS) die_dm("dmBufferCreatePool");
    dmParamsDestroy(spec);
    if (vlDMPoolRegister(svr, path, drn, pool) < 0) die_vl("vlDMPoolRegister");
    if (vlSelectEvents(svr, path, VLTransferCompleteMask | VLTransferFailedMask | VLStreamPreemptedMask) < 0)
        die_vl("vlSelectEvents");
}

/* 1 for a picture with a frame's lower lines. The numbers go by turns. */
static int kind_of(DMbuffer b)
{
    return (int)(dmBufferGetUSTMSCpair(b).msc & 1) == 0;
}

/* The newest captured picture of each kind, or NULL, freeing older ones.
 * Returns how many came. */
static int newest_pictures(DMbuffer out[2])
{
    VLEvent ev;
    DMbuffer b;
    int came = 0, k;

    out[0] = out[1] = NULL;
    while (vlEventRecv(svr, path, &ev) == 0) {
        switch (ev.reason) {
        case VLTransferComplete:
            if (vlEventToDMBuffer(&ev, &b) < 0) die_vl("vlEventToDMBuffer");
            k = kind_of(b);
            if (out[k] != NULL) dmBufferFree(out[k]);
            out[k] = b;
            newest = k;
            came++;
            break;
        case VLTransferFailed:
            if (vlBeginTransfer(svr, path, 0, NULL) < 0) die_vl("vlBeginTransfer");
            break;
        case VLStreamPreempted:
            die("another program took the video input");
            break;
        }
    }
    if (vlGetErrno() != VLAgain && !came) die_vl("vlEventRecv");
    return came;
}

/* ------------------------------------------------------------------- GL */

extern int iris_call(int number, ...);  /* iriscall.s */

static GLuint make_texture(int w, int h, int *tw, int *th)
{
    GLuint t;
    GLint max;

    for (*tw = 1; *tw < w; *tw *= 2) ;
    for (*th = 1; *th < h; *th *= 2) ;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max);
    if (*tw > max || *th > max) die("the picture is larger than the largest texture");
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8_EXT, *tw, *th, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    check_gl("make_texture");
    return t;
}

static void size_output(void)
{
    if (tex_back != 0) glDeleteTextures(1, &tex_back);
    if (tex_half != 0) glDeleteTextures(1, &tex_half);
    tex_half = make_texture(win_w / 2, win_h / 2, &half_w, &half_h);
    tex_back = make_texture(win_w, win_h, &back_w, &back_h);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glReadBuffer(target);
    glClear(GL_COLOR_BUFFER_BIT);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, win_w, win_h);
    check_gl("size_output");
}

/* Whether the output window is on the screen: neither hidden nor an icon. */
static void on_view_map(Widget w, XtPointer which, XEvent *e, Boolean *more)
{
    (void)w;
    (void)which;
    (void)more;
    if (e->type == MapNotify) view_mapped = 1;
    if (e->type == UnmapNotify) view_mapped = 0;
}

static Bool is_map(Display *d, XEvent *e, XPointer arg)
{
    (void)d;
    return e->type == MapNotify && e->xmap.window == *(Window *)arg;
}

/* The window round the picture, after the viewers of Open Inventor: SGI's
 * thumbwheels to turn what is seen and to go nearer, and to the right the
 * arrow, the hand and the way home. The picture has a window of its own in
 * it, as GL wants another visual than Motif. */
#define WHEEL 24                /* how wide a thumbwheel is */
static Widget view_area, arrow_button;
static int view_held = 0, held_x, held_y;       /* the button that turns it, and where the pointer was */
static double held_at;
static float spin_x = 0.0f, spin_y = 0.0f, spun_x, spun_y;     /* degrees a second; where that brought it */

/* In a flight through the streets the wheels turn along: Roty with every
 * corner, Dolly with the way flown. That is only how they look, in their own
 * units on top of what is set. A wheel in the hand is left alone. */
#define ONCE_ROUND 240            /* once round, for Dolly without ends */
static int flying = 0, wheel_held = -1, wheel_at[3];
static float rolled[3];

static void on_wheel(Widget w, XtPointer which, XtPointer call)
{
    SgThumbWheelCallbackStruct *c = (SgThumbWheelCallbackStruct *)call;
    int p = (int)((struct param *)which - par), i = p - P_ROTX, v = c->value;

    (void)w;
    /* The right button sends it to 0, wherever the flight has turned it. */
    if (c->reason == XmCR_DRAG || wheel_held == p || v != 0 || wheel_at[i] == 0) v -= (int)floor(rolled[i] + 0.5f);
    wheel_held = c->reason == XmCR_DRAG ? p : -1;
    if (p == P_ROTX) set_param(p, round_off(-0.1f * v));        /* its front goes where the wheel goes */
    else if (p == P_ROTY) set_param(p, round_off(0.1f * v));
    else set_param(p, 0.01f * v);
    par[p].stale = flying && wheel_held < 0;    /* else the wheel is there already */
    learn_from(p);
    osc_send(p);
    say_value(p);
}

static void show_wheel(int p)
{
    float v = SET(p) * (p == P_ROTX ? -10.0f : p == P_ROTY ? 10.0f : 100.0f);

    if (wheel_held == p) return;
    wheel_at[p - P_ROTX] = (int)floor(v + 0.5f) + (int)floor(rolled[p - P_ROTX] + 0.5f);
    SgThumbWheelSetValue(par[p].w, wheel_at[p - P_ROTX]);
}

static Widget make_wheel(int p)
{
    Widget w = XtVaCreateManagedWidget("wheel", sgThumbWheelWidgetClass, XtParent(view_area), XmNorientation, p == P_ROTY ? XmHORIZONTAL : XmVERTICAL,
                                       XmNminimum, p == P_DOLLY ? -100 : 0, XmNmaximum, p == P_DOLLY ? 100 : 0, SgNhomePosition, 0, XmNvalue, 0,
                                       SgNangleRange, p == P_DOLLY ? 300 : 0, SgNunitsPerRotation, p == P_DOLLY ? ONCE_ROUND : 3600, SgNshowHomeButton, False,
                                       XmNwidth, p == P_ROTY ? 140 : WHEEL, XmNheight, p == P_ROTY ? WHEEL : 140, NULL);

    XtAddCallback(w, XmNvalueChangedCallback, on_wheel, (XtPointer)&par[p]);
    XtAddCallback(w, XmNdragCallback, on_wheel, (XtPointer)&par[p]);
    par[p].w = w;
    par[p].stale = 1;
    return w;
}

static void on_view_home(Widget w, XtPointer which, XtPointer call)
{
    int p;

    (void)w;
    (void)which;
    (void)call;
    keep_look(-1, 0);
    spin_x = spin_y = 0.0f;
    for (p = P_ROTX; p <= P_DOLLY; p++) {
        set_param(p, par[p].start);
        osc_send(p);
    }
    say("The view is back at its start");
}

/* The hand or the arrow. */
static void on_view_mode(Widget w, XtPointer which, XtPointer call)
{
    (void)which;
    (void)call;
    XmToggleButtonSetState(hand_button, w == hand_button, False);
    XmToggleButtonSetState(arrow_button, w == arrow_button, False);
    say(w == hand_button ? "A drag in the output turns the effect; the middle button goes nearer" : "A drag in the output stirs the effect");
}

/* A button of the window with a picture on it, 20 x 20. */
static Widget make_icon(WidgetClass class, unsigned char *bits, Widget above, char *name, char *help)
{
    Widget w = XtVaCreateManagedWidget("icon", class, XtParent(view_area), XmNtopAttachment, above == NULL ? XmATTACH_FORM : XmATTACH_WIDGET,
                                       XmNtopWidget, above, XmNrightAttachment, XmATTACH_FORM, NULL);
    Pixel fore, back;
    Pixmap p;
    int depth;

    XtVaGetValues(w, XmNforeground, &fore, XmNbackground, &back, XmNdepth, &depth, NULL);
    p = XCreatePixmapFromBitmapData(dpy, DefaultRootWindow(dpy), (char *)bits, 20, 20, fore, back, depth);
    XtVaSetValues(w, XmNlabelType, XmPIXMAP, XmNlabelPixmap, p, NULL);
    if (class == xmToggleButtonWidgetClass) {
        XtVaSetValues(w, XmNindicatorOn, False, XmNshadowThickness, 2, NULL);
        XtAddCallback(w, XmNvalueChangedCallback, on_view_mode, NULL);
    }
    tip_for(w, name, help, NULL);
    return w;
}

static void on_view_size(Widget w, XtPointer which, XtPointer call)
{
    Dimension wide, high;

    (void)w;
    (void)which;
    (void)call;
    if (win == None) return;
    XtVaGetValues(view_area, XmNwidth, &wide, XmNheight, &high, NULL);
    XResizeWindow(dpy, win, wide > MAX_WIN ? MAX_WIN : wide < 1 ? 1 : wide, high > MAX_WIN ? MAX_WIN : high < 1 ? 1 : high);
}

/* The window so large that the picture is w x h. */
static void size_view(int w, int h)
{
    Dimension wide, high, in_w, in_h;

    XtVaGetValues(view_shell, XmNwidth, &wide, XmNheight, &high, NULL);
    XtVaGetValues(view_area, XmNwidth, &in_w, XmNheight, &in_h, NULL);
    XtVaSetValues(view_shell, XmNwidth, (int)wide + w - (int)in_w, XmNheight, (int)high + h - (int)in_h, NULL);
}

static void open_view(void)
{
    static unsigned char arrow[] = {
        0x10, 0x00, 0x00, 0x30, 0x00, 0x00, 0x70, 0x00, 0x00, 0xf0, 0x00, 0x00, 0xf0, 0x01, 0x00, 0xf0, 0x03, 0x00, 0xf0, 0x07,
        0x00, 0xf0, 0x0f, 0x00, 0xf0, 0x1f, 0x00, 0xf0, 0x03, 0x00, 0xb0, 0x03, 0x00, 0x10, 0x03, 0x00, 0x00, 0x06, 0x00, 0x00,
        0x06, 0x00, 0x00, 0x0c, 0x00, 0x00, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    }, hand[] = {
        0x00, 0x06, 0x00, 0xc0, 0x36, 0x00, 0xc0, 0x36, 0x00, 0xd8, 0x36, 0x00, 0xd8, 0x36, 0x00, 0xd8, 0x36, 0x00, 0xd8, 0x36,
        0x00, 0xd8, 0xb6, 0x01, 0xf8, 0xbf, 0x01, 0xf8, 0xff, 0x01, 0xf8, 0xff, 0x01, 0xf8, 0xff, 0x01, 0xf8, 0xff, 0x01, 0xf0,
        0xff, 0x01, 0xf0, 0xff, 0x00, 0xe0, 0xff, 0x00, 0xc0, 0x7f, 0x00, 0xc0, 0x7f, 0x00, 0xc0, 0x7f, 0x00, 0x00, 0x00, 0x00
    }, home[] = {
        0x00, 0x06, 0x00, 0x00, 0xcf, 0x00, 0x80, 0xdf, 0x00, 0xc0, 0xff, 0x00, 0xe0, 0x7f, 0x00, 0xf0, 0xff, 0x00, 0xf8, 0xff,
        0x01, 0xfc, 0xff, 0x03, 0xf0, 0xff, 0x00, 0xf0, 0xff, 0x00, 0xf0, 0xf8, 0x00, 0xf0, 0xf8, 0x00, 0xf0, 0xf8, 0x00, 0xf0,
        0xf8, 0x00, 0xf0, 0xf8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };
    Widget form, rotx, roty, dolly, name[3];
    Dimension wide, high;
    int i;

    view_shell = XtVaCreatePopupShell("output", topLevelShellWidgetClass, top, XmNtitle, "o2fx output", XmNiconName, "o2fx output",
                                      XmNdeleteResponse, XmDO_NOTHING, XmNallowShellResize, False, NULL);
    XmAddWMProtocolCallback(view_shell, XmInternAtom(dpy, "WM_DELETE_WINDOW", False), on_quit, NULL);
    form = XtVaCreateManagedWidget("view", xmFormWidgetClass, view_shell, XmNhorizontalSpacing, 4, XmNverticalSpacing, 4, NULL);
    view_area = XtVaCreateManagedWidget("picture", xmDrawingAreaWidgetClass, form, XmNwidth, win_w, XmNheight, win_h, XmNmarginWidth, 0,
                                        XmNmarginHeight, 0, XmNbackground, BlackPixel(dpy, DefaultScreen(dpy)), NULL);
    rotx = make_wheel(P_ROTX);
    roty = make_wheel(P_ROTY);
    dolly = make_wheel(P_DOLLY);
    for (i = 0; i < 3; i++) {
        name[i] = make(xmLabelWidgetClass, form, "name", par[P_ROTX + i].label);
        XtVaSetValues(name[i], XmNbottomAttachment, XmATTACH_FORM, XmNbottomOffset, 7, NULL);
    }
    arrow_button = make_icon(xmToggleButtonWidgetClass, arrow, NULL, "Arrow", "A drag in the output stirs Rubber, Particles and Ink.");
    hand_button = make_icon(xmToggleButtonWidgetClass, hand, arrow_button, "Hand",
                            "A drag in the output turns the effect. Let go while it moves\nand it goes on turning; click to stop it. The middle\nbutton goes nearer or farther.");
    home_button = make_icon(xmPushButtonWidgetClass, home, hand_button, "Home", "Puts Rotx, Roty and Dolly back to where they start,\nand stops the turning.");
    XtAddCallback(home_button, XmNactivateCallback, on_view_home, NULL);
    XmToggleButtonSetState(hand_button, True, False);

    /* Rotx at the foot of the left side, Roty along the bottom, Dolly on the right. */
    XtVaSetValues(roty, XmNbottomAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_WIDGET, XmNleftWidget, name[1], NULL);
    XtVaSetValues(name[0], XmNleftAttachment, XmATTACH_FORM, NULL);
    XtVaSetValues(name[1], XmNleftAttachment, XmATTACH_WIDGET, XmNleftWidget, name[0], XmNleftOffset, 14, NULL);
    XtVaSetValues(name[2], XmNrightAttachment, XmATTACH_FORM, NULL);
    XtVaSetValues(rotx, XmNleftAttachment, XmATTACH_FORM, XmNleftOffset, 6, XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, roty, NULL);
    XtVaSetValues(dolly, XmNrightAttachment, XmATTACH_FORM, XmNrightOffset, 6, XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, roty, NULL);
    XtVaSetValues(view_area, XmNtopAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_WIDGET, XmNleftWidget, rotx, XmNleftOffset, 6,
                  XmNrightAttachment, XmATTACH_WIDGET, XmNrightWidget, home_button, XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, roty, NULL);
    XtAddCallback(view_area, XmNresizeCallback, on_view_size, NULL);
    XtRealizeWidget(view_shell);
    size_view(win_w, win_h);
    XtVaGetValues(view_shell, XmNwidth, &wide, XmNheight, &high, NULL);
    XtVaSetValues(view_shell, XmNmaxWidth, (int)wide + MAX_WIN - win_w, XmNmaxHeight, (int)high + MAX_WIN - win_h,
                  XmNminWidth, (int)wide + 240 - win_w, XmNminHeight, (int)high + 240 - win_h, NULL);
    XtAddEventHandler(view_shell, StructureNotifyMask, False, on_view_map, NULL);
    XtPopup(view_shell, XtGrabNone);
}

/* What a drag with the hand does: half a turn from side to side. */
static void hold_view(XEvent *e)
{
    int x = e->type == MotionNotify ? e->xmotion.x : e->xbutton.x, y = e->type == MotionNotify ? e->xmotion.y : e->xbutton.y;
    float dx, dy, dt;
    double t = now();

    if (e->type == ButtonPress) {
        if (view_held) return;
        keep_look(-1, 0);
        view_held = e->xbutton.button;
        spin_x = spin_y = 0.0f;
    } else if (e->type == ButtonRelease) {
        if ((int)e->xbutton.button != view_held) return;
        view_held = 0;
        /* It rested before it was let go. */
        if (t - held_at > 0.12 || fabs(spin_x) + fabs(spin_y) < 8.0f) spin_x = spin_y = 0.0f;
        spun_x = SET(P_ROTX);
        spun_y = SET(P_ROTY);
        return;
    } else if (view_held == Button2) {
        set_param(P_DOLLY, SET(P_DOLLY) + 2.0f * (held_y - y) / win_h);
        osc_send(P_DOLLY);
    } else {
        dx = 180.0f * (x - held_x) / win_w;
        dy = 180.0f * (y - held_y) / win_h;
        dt = (float)(t - held_at);
        if (dt < 0.01f) dt = 0.01f;
        spin_x += 0.4f * (dy / dt - spin_x);
        spin_y += 0.4f * (dx / dt - spin_y);
        spun_x = round_off(SET(P_ROTX) + dy);
        spun_y = round_off(SET(P_ROTY) + dx);
        set_param(P_ROTX, spun_x);
        set_param(P_ROTY, spun_y);
        osc_send(P_ROTX);
        osc_send(P_ROTY);
    }
    held_x = x;
    held_y = y;
    held_at = t;
}

static void open_output(void)
{
    static int attr[] = { GLX_RGBA, GLX_DOUBLEBUFFER, GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, GLX_DEPTH_SIZE, 1, None };
    static int attr_any[] = { GLX_RGBA, GLX_DOUBLEBUFFER, GLX_RED_SIZE, 1, GLX_GREEN_SIZE, 1, GLX_BLUE_SIZE, 1, GLX_DEPTH_SIZE, 1, None };
    XVisualInfo *vi;
    XSetWindowAttributes swa;
    XEvent e;
    Window own[2];

    vi = glXChooseVisual(dpy, DefaultScreen(dpy), attr);
    if (vi == NULL) vi = glXChooseVisual(dpy, DefaultScreen(dpy), attr_any);
    if (vi == NULL) die("no double-buffered RGB visual");
    ctx = glXCreateContext(dpy, vi, NULL, True);
    if (ctx == NULL) die("glXCreateContext failed");
    swa.colormap = XCreateColormap(dpy, RootWindow(dpy, vi->screen), vi->visual, AllocNone);
    swa.border_pixel = 0;
    swa.event_mask = StructureNotifyMask | KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask | ButtonMotionMask;
    open_view();
    win = XCreateWindow(dpy, XtWindow(view_area), 0, 0, win_w, win_h, 0, vi->depth, InputOutput,
                        vi->visual, CWColormap | CWBorderPixel | CWEventMask, &swa);
    own[0] = win;
    own[1] = XtWindow(view_shell);
    XSetWMColormapWindows(dpy, own[1], own, 2);
    XMapWindow(dpy, win);
    XIfEvent(dpy, &e, is_map, (XPointer)&win);
    if (!glXMakeCurrent(dpy, win, ctx)) die("glXMakeCurrent failed");
}

static int x_error;             /* the last X error, for calls that may fail */

static int note_x_error(Display *d, XErrorEvent *e)
{
    (void)d;
    x_error = e->error_code;
    return 0;
}

/* The drawable the effects draw in. */
static void draw_there(void)
{
    if (!glXMakeCurrent(dpy, hidden ? pbuf : win, hidden ? pbuf_ctx : ctx)) die("glXMakeCurrent failed");
}

/* A pbuffer as large as the window. 0 if there is none to be had. */
static int size_hidden(void)
{
    static int attr[] = { GLX_PRESERVED_CONTENTS_SGIX, True, None };
    XErrorHandler old;
    int ok;

    if (pbuf != None) {
        glXMakeCurrent(dpy, win, ctx);
        glXDestroyGLXPbufferSGIX(dpy, pbuf);
    }
    if (out_pixels != NULL) free(out_pixels);
    out_pixels = (unsigned int *)memalign(4096, win_w * win_h * 4);
    if (out_pixels == NULL) die("out of memory");
    x_error = 0;
    old = XSetErrorHandler(note_x_error);
    pbuf = glXCreateGLXPbufferSGIX(dpy, pbuf_config, win_w, win_h, attr);
    XSync(dpy, False);
    ok = pbuf != None && x_error == 0;
    if (ok) {
        ok = glXMakeCurrent(dpy, pbuf, pbuf_ctx);
        XSync(dpy, False);
        ok = ok && x_error == 0 && glGetError() == GL_NO_ERROR;
    }
    XSetErrorHandler(old);
    if (!ok) {
        pbuf = None;
        glXMakeCurrent(dpy, win, ctx);
    }
    return ok;
}

/* Draw out of sight from now on, if IRIS takes the picture and the O2 has a
 * pbuffer with 8 bits of each colour and a depth buffer. */
static void open_hidden(void)
{
    static int attr[] = { GLX_RENDER_TYPE_SGIX, GLX_RGBA_BIT_SGIX, GLX_DRAWABLE_TYPE_SGIX, GLX_PBUFFER_BIT_SGIX,
                          GLX_X_RENDERABLE_SGIX, False, GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8,
                          GLX_DEPTH_SIZE, 1, None };
    GLXFBConfigSGIX *c;
    const char *no = NULL;
    int n = 0, twice = 0;

    if (!syphon || by_window) return;
    if ((n = iris_call(HD_CALL, OUT_SHOW, 0, 0, 0, 0)) < 0) {
        no = n == -ENODEV ? "this IRIS has no Syphon" : "this IRIS does not take pictures";
    } else {
        n = 0;
        c = glXChooseFBConfigSGIX(dpy, DefaultScreen(dpy), attr, &n);
        if (c == NULL || n < 1) {
            no = "no pbuffer with 8-bit colours and depth";
        } else {
            pbuf_config = c[0];
            glXGetFBConfigAttribSGIX(dpy, pbuf_config, GLX_DOUBLEBUFFER, &twice);
            pbuf_ctx = glXCreateContextWithConfigSGIX(dpy, pbuf_config, GLX_RGBA_TYPE_SGIX, ctx, True);
            if (pbuf_ctx == NULL) no = "no context for the pbuffer";
            else if (!size_hidden()) no = "the pbuffer cannot be used";
        }
    }
    if (no != NULL) {
        fprintf(stderr, "o2fx: %s: Syphon gets what the screen shows of the output window\n", no);
        return;
    }
    hidden = 1;
    target = twice ? GL_BACK : GL_FRONT;
}

static int out_error = 0;       /* why IRIS did not take the last picture, or 0 */

/* Give the finished picture to IRIS, and put a copy in the window. */
static void show_hidden(void)
{
    /* Written before each call: IRIS reads only from pages just used, and a
     * compiler may leave out reading a constant to no end. */
    static volatile char name[8];
    int y, x, rows, strip = 131072 / (win_w * 4), tries, got = 0;
    volatile char *page;

    glReadBuffer(target);
    glReadPixels(0, 0, win_w, win_h, GL_RGBA, GL_UNSIGNED_BYTE, out_pixels);
    lap(LAP_READ);
    /* As GL has them, the bottom row first. */
    for (y = 0; y < win_h && got >= 0; y += strip) {
        rows = win_h - y < strip ? win_h - y : strip;
        for (tries = 0; tries < 100; tries++) {
            page = (volatile char *)(out_pixels + y * win_w);
            for (x = 0; x < rows * win_w * 4; x += 4096) (void)page[x];
            (void)page[rows * win_w * 4 - 1];
            got = iris_call(HD_CALL, OUT_ROWS, win_w, win_h, y, rows, out_pixels + y * win_w);
            if (got != -HD_NEED_PAGE) break;
        }
    }
    for (tries = got < 0 ? 100 : 0; tries < 100; tries++) {
        name[0] = 'o';
        name[1] = '2';
        name[2] = 'f';
        name[3] = 'x';
        got = iris_call(HD_CALL, OUT_SHOW, win_w, win_h, name, 4);
        if (got != -HD_NEED_PAGE) break;
    }
    if (got < 0 && out_error == 0) fprintf(stderr, "o2fx: IRIS does not take the picture for Syphon: error %d. Try -W\n", -got);
    out_error = got < 0 ? -got : 0;
    lap(LAP_GIVE);
}

/* The window is only for whoever sits here: the show has the picture already.
 * Drawn straight to the screen, there is no wait for the refresh, which with
 * the drawing took 21 of 50 ms. Without Syphon it is the output, and gets all. */
static void show_window(void)
{
    static double shown = 0.0;
    double t = now();

    if (out_error == 0 && !view_mapped) return;         /* nobody sees it */
    if (out_error == 0 && !ON(P_PREVIEW) && t - shown < 1.0 / PREVIEWS) return;
    shown = t;
    if (!glXMakeCurrent(dpy, win, ctx)) die("glXMakeCurrent failed");
    glViewport(0, 0, win_w, win_h);
    glDrawBuffer(out_error == 0 ? GL_FRONT : GL_BACK);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glRasterPos2f(-1.0f, -1.0f);
    glDrawPixels(win_w, win_h, GL_RGBA, GL_UNSIGNED_BYTE, out_pixels);
    if (out_error == 0) glFlush();
    else glXSwapBuffers(dpy, win);
    draw_there();
}

/* A picture of w x h into its texture, coarser for the mosaic and with fewer
 * colours for the posterise. */
/* The picture in small, where the processor can see it: colours for the
 * particles and the meshes. */
#define TINY_W 64
#define TINY_H 48

/* One for what goes into each node, and the video's; `tiny` is the one in use. */
static unsigned char tinies[NODES + 1][TINY_H][TINY_W][3], (*tiny)[TINY_W][3] = tinies[NODES];
static int tiny_from = NODES;

static int uses_tiny(int shape)
{
    return shape == PARTICLES || shape == FAN || shape == NET || shape == MESH || shape == CITY || shape == INK || shape == BALLS || shape == POLY;
}

/* Those that take their colours from the small one and show no picture. An HD
 * picture is not put in its texture for them: that is a third of the work. */
static int no_picture(int shape)
{
    return shape == FAN || shape == NET || shape == MESH;
}

static int none_shown(void)
{
    if (shown_in() != IN_EFFECT) return 0;
    return no_picture((int)V(P_SHAPE)) && (melted >= 1.0f || no_picture(last_shape));
}

static int tiny_wanted(void)
{
    int i;

    for (i = 0; i < SHAPES; i++) if (uses_tiny(i) && in_use(i)) return 1;
    return 0;
}

static void take_tiny(unsigned int *from, int w, int h)
{
    unsigned char *a;
    int x, y, dx = w / TINY_W / 4, dy = h / TINY_H / 4, i, j, k, rgb[3];

    for (y = 0; y < TINY_H; y++)
        for (x = 0; x < TINY_W; x++) {
            a = (unsigned char *)(from + (y * h / TINY_H) * w + x * w / TINY_W);
            /* Eight points of it, or a sharp picture would flicker here. */
            rgb[0] = rgb[1] = rgb[2] = 4;
            for (j = 0; j < 4; j++, a += dy * w * 4)
                for (i = j & 1; i < 4; i += 2)
                    for (k = 0; k < 3; k++) rgb[k] += a[i * dx * 4 + k];
            for (k = 0; k < 3; k++) tiny[y][x][k] = (unsigned char)(rgb[k] >> 3);
        }
}

static int sees_picture(void);
static int tiny_new;            /* `tiny` is of a new picture */
static int hd_late = 0;         /* the HD texture is older than hd_pixels */

static void upload(unsigned int *from, int w, int h, struct field *f)
{
    static int since = 0;
    static unsigned int *small = NULL;
    unsigned int *to, *line, mask;
    int step = (int)(V(P_MOSAIC) + 0.5f), cut = (int)(V(P_POSTER) + 0.5f), down, x, y;

    /* Now and then when nothing uses it, to have one if the picture freezes. */
    if (tiny_wanted() || sees_picture() || ++since >= 15) {
        since = 0;
        take_tiny(from, w, h);
        tiny_new = 1;
    }
    if (f == &field[HD]) {
        hd_late = none_shown();
        if (hd_late) {
            f->have = 1;
            return;
        }
    }
    glBindTexture(GL_TEXTURE_2D, f->tex);
    if (step <= 1 && cut == 0) {
        f->w = w;
        f->h = h;
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, from);
    } else {
        if (small == NULL) small = (unsigned int *)malloc(HD_W * HD_H * 4);
        if (small == NULL) die("out of memory");
        /* A field has half the lines, so a square block takes half as many. */
        down = f == &field[HD] ? step : step / 2;
        if (down < 1) down = 1;
        f->w = w / step;
        f->h = h / down;
        mask = (0xffu << cut) & 0xffu;
        mask |= mask << 8;
        mask |= mask << 16;
        to = small;
        for (y = 0; y < f->h; y++) {
            line = from + (y * down + down / 2) * w + step / 2;
            for (x = 0; x < f->w; x++, line += step) *to++ = *line & mask;
        }
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, f->w, f->h, GL_RGBA, GL_UNSIGNED_BYTE, small);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, step > 1 ? GL_NEAREST : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, step > 1 ? GL_NEAREST : GL_LINEAR);
    f->have = 1;
    past_new = 1;
}

/* A captured field. Takes the buffer over. */
static void upload_field(DMbuffer b, struct field *f)
{
    unsigned int *from = (unsigned int *)dmBufferMapData(b);

    if (from == NULL) die_dm("dmBufferMapData");
    upload(from, vid_w, vid_h, f);
    dmBufferFree(b);
}

/* ------------------------------------------------------------- HD input */

static unsigned int *hd_pixels;
static int hd_number = 0;       /* the last frame taken */
static const char *hd_wrong = NULL;

/* The number of the newest frame; hd_number if there is no newer, -1 when
 * there will be none. */
static int hd_newest(void)
{
    int n = iris_call(HD_CALL, HD_GRAB, HD_W, HD_H, hd_number);

    if (n >= 0) return n;
    hd_wrong = n == -ENODEV ? "HD input: the machine has no camera entry"
             : n == -EIO ? "HD input: IRIS cannot open the camera; see its log"
             : "HD input: this IRIS does not have it";
    return -1;
}

/* Frame n into hd_pixels; 0 if it has gone meanwhile. */
static int hd_take(int n)
{
    int y, x, tries, got = -1, rows;
    volatile char *page;

    if (hd_pixels == NULL && (hd_pixels = (unsigned int *)memalign(4096, HD_W * HD_H * 4)) == NULL) die("out of memory");
    for (y = 0; y < HD_H; y += HD_STRIP) {
        rows = HD_H - y < HD_STRIP ? HD_H - y : HD_STRIP;
        for (tries = 0; tries < 100; tries++) {
            /* The call needs the pages in the TLB, and writable. */
            for (x = 0; x < rows * HD_W * 4; x += 4096) {
                page = (volatile char *)(hd_pixels + y * HD_W) + x;
                *page = *page;
            }
            got = iris_call(HD_CALL, HD_ROWS, n, y, rows, hd_pixels + y * HD_W);
            if (got != -HD_NEED_PAGE) break;
        }
        if (got != rows) return 0;
    }
    hd_number = n;
    return 1;
}

/* --------------------------------------------------------- video source */

static char input_note[300];    /* for the status line, until input_until */
static double input_until = 0.0;

/* The name of source n, or of the one that is on for 0. Its number, or the
 * error negated. */
static int input_name(int n, char *name, int size)
{
    int tries, got = -1, x;

    for (tries = 0; tries < 100; tries++) {
        for (x = 0; x < size; x += 1024) ((volatile char *)name)[x] = 0;    /* IRIS writes only to pages that are there */
        ((volatile char *)name)[size - 1] = 0;
        got = iris_call(HD_CALL, IN_NAME, n, name, size);
        if (got != -HD_NEED_PAGE) break;
    }
    return got;
}

/* Send `address`, with n before the text if there is one. */
static void osc_send_text(const char *address, int n, const char *text)
{
    char m[512];
    int at, v = htonl(n);

    if (osc_fd < 0 || strlen(address) + strlen(text) > 400) return;
    strcpy(m, address);
    at = osc_pad(m, (int)strlen(m));
    strcpy(m + at, n > 0 ? ",is" : ",s");
    at = osc_pad(m, at + (int)strlen(m + at));
    if (n > 0) {
        memcpy(m + at, &v, 4);
        at += 4;
    }
    strcpy(m + at, text);
    at = osc_pad(m, at + (int)strlen(text));
    sendto(osc_fd, m, at, 0, (struct sockaddr *)&osc_to, sizeof osc_to);
}

static void input_tell(void)
{
    char name[256];

    if (input_name(0, name, sizeof name) > 0) osc_send_text("/input/current", 0, name);
}

/* What came of a change: show it, and say it if it worked. */
static void input_changed(int got)
{
    char name[256];

    if (got >= 0 && input_name(0, name, sizeof name) > 0) {
        sprintf(input_note, "Input: %s", name);
        osc_send_text("/input/current", 0, name);
    } else {
        strcpy(input_note, got == -ENODEV ? "Input: the machine has no camera entry"
                         : got == -EINVAL ? "Input: there is no such source, or this IRIS cannot change it"
                         : "Input: IRIS could not change it");
    }
    set_status(input_note);
    input_until = now() + 3.0;
}

/* The status line says it for a while. */
static void say(const char *text)
{
    if (status_area == NULL) return;    /* before there is a panel */
    set_status(text);
    input_until = now() + 3.0;
}

static void input_choose(int n)
{
    input_changed(iris_call(HD_CALL, IN_CHOOSE, n));
}

/* The one before what is on; before the first comes the last. */
static void input_before(void)
{
    char name[256];
    int n = input_name(0, name, sizeof name);

    if (n < 0) {
        input_changed(n);
        return;
    }
    if (n <= 1) for (n = 1; n < 100 && input_name(n, name, sizeof name) > 0; n++) ;
    input_choose(n > 1 ? n - 1 : 1);
}

static void input_named(const char *name, int len)
{
    char copy[256];
    int tries, got = -1;

    if (len < 1 || len > (int)sizeof copy) return;
    memcpy(copy, name, len);
    for (tries = 0; tries < 100; tries++) {
        copy[0] = copy[0];
        got = iris_call(HD_CALL, IN_NAMED, copy, len);
        if (got != -HD_NEED_PAGE) break;
    }
    input_changed(got);
}

static void input_list(void)
{
    char name[256];
    int n;

    for (n = 1; n < 100 && input_name(n, name, sizeof name) > 0; n++) osc_send_text("/input/item", n, name);
}

/* -------------------------------------------------------------- effects */

/* A wide picture comes with bars above and below, as video is 4 by 3. Crop
 * leaves them out; then what it is drawn on is made wide too, or takes the
 * middle of it. */
#define WIDE (16.0f / 9.0f)
#define WHOLE (cur == &field[HD] || (cur == &node_pic && hd && field[HD].have))
#define CUT (WHOLE || ON(P_CROP))    /* the HD input has no bars */
static float cur_across = 1.0f; /* how much of the width is used */

/* What is drawn next is `shape` times as wide as high. */
static void onto(float shape)
{
    cur_across = shape < WIDE ? shape / WIDE : 1.0f;
}

/* How high the picture is, where one with its bars has a height of 1. */
static float height(void)
{
    return CUT ? 0.75f : 1.0f;
}

/* The place s across and t up the picture, both 0 to 1. */
static void in_picture(float *s, float *t)
{
    if (tiny_from < NODES) {    /* what goes into a node stands upright and has no bars */
        *s = 0.5f + (*s - 0.5f) * cur_across;
        return;
    }
    if (CUT) {
        *s = 0.5f + (*s - 0.5f) * cur_across;
        *t = 0.5f + (*t - 0.5f) * (WHOLE ? 0.996f : 0.745f);   /* a little inside the bars */
    }
    if (ON(P_MIRROR)) *s = 1.0f - *s;
    if (!ON(P_FLIP)) *t = 1.0f - *t;    /* the video's first line is its top one */
}

static void spot_of(float *s, float *t)
{
    if (cur == &node_pic) {     /* it stands upright and has no bars */
        *s = (node_edge + (0.5f + (*s - 0.5f) * cur_across) * (node_pic.w - 2.0f * node_edge)) / node_pic.tex_w;
        *t = (node_edge + *t * (node_pic.h - 2.0f * node_edge)) / node_pic.tex_h;
        return;
    }
    in_picture(s, t);
    *s *= (float)cur->w / cur->tex_w;
    *t = (*t + cur_line / vid_h) * cur->h / cur->tex_h;
}

static void at_picture(float s, float t)
{
    spot_of(&s, &t);
    glTexCoord2f(s, t);
}

static void picture_quad(float w, float h)
{
    glBegin(GL_QUADS);
    at_picture(0.0f, 0.0f); glVertex2f(-w, -h);
    at_picture(1.0f, 0.0f); glVertex2f(w, -h);
    at_picture(1.0f, 1.0f); glVertex2f(w, h);
    at_picture(0.0f, 1.0f); glVertex2f(-w, h);
    glEnd();
}

static void flat_view(void)
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

/* What the wheels of the output window ask for. */
static float how_far(void)
{
    return 3.0f * (float)pow(2.0, -1.1 * V(P_DOLLY));
}

/* The same for a camera inside: a longer lens. */
static float lens(void)
{
    return (float)pow(2.0, -0.7 * V(P_DOLLY));
}

static float held_in(float a, float low, float high)
{
    return a < low ? low : a > high ? high : a;
}

/* Straight on, for what turns by itself. */
static void plain_view(void)
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspective(45.0, (double)win_w / win_h, 0.5, 40.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(0.0f, 0.0f, -how_far());
}

static void turn_view(void)
{
    glRotatef(V(P_ROTX), 1.0f, 0.0f, 0.0f);
    glRotatef(V(P_ROTY), 0.0f, 1.0f, 0.0f);
}

static void deep_view(void)
{
    plain_view();
    turn_view();
}

/* The last picture put out, moved a little and dimmed. */
static void draw_trails(void)
{
    float aspect = (float)win_w / win_h, s = (float)win_w / back_w, t = (float)win_h / back_h;

    flat_view();
    glTranslatef(V(P_SHIFT_X), V(P_SHIFT_Y), 0.0f);
    glScalef(V(P_ZOOM) / aspect, V(P_ZOOM), 1.0f);
    glRotatef(V(P_TURN), 0.0f, 0.0f, 1.0f);
    glColor3f(V(P_KEEP), V(P_KEEP), V(P_KEEP));
    glBindTexture(GL_TEXTURE_2D, tex_back);
    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 0.0f); glVertex2f(-aspect, -1.0f);
    glTexCoord2f(s, 0.0f);    glVertex2f(aspect, -1.0f);
    glTexCoord2f(s, t);       glVertex2f(aspect, 1.0f);
    glTexCoord2f(0.0f, t);    glVertex2f(-aspect, 1.0f);
    glEnd();
}

/* Wedges of the picture, every other one turned over. */
static void draw_kaleidoscope(float angle)
{
    int n = 2 * (2 + (int)(V(P_AMOUNT) * 6.0f + 0.5f)), i;
    float step = (float)PI / n * 2.0f, turn = angle * (float)PI / 180.0f, a, at, near = 0.5f - 0.27f * beat;    /* a beat looks closer */

    glScalef((float)win_h / win_w, 1.0f, 1.0f);
    glBegin(GL_TRIANGLE_FAN);
    at_picture(0.5f, 0.5f);
    glVertex2f(0.0f, 0.0f);
    for (i = 0; i <= n; i++) {
        a = i * step;
        at = turn + (i & 1 ? step : 0.0f);
        at_picture(0.5f + near * (float)cos(at), 0.5f + near * (float)sin(at));
        glVertex2f(2.2f * (float)cos(a), 2.2f * (float)sin(a));
    }
    glEnd();
}

/* A colour round the wheel, 0 to 1. */
static void wheel(float at, float light)
{
    at *= 2.0f * (float)PI;
    glColor3f(light * V(P_RED) * (0.6f + 0.4f * (float)cos(at)), light * V(P_GREEN) * (0.6f + 0.4f * (float)cos(at - 2.1f)),
              light * V(P_BLUE) * (0.6f + 0.4f * (float)cos(at + 2.1f)));
}

/* Liquid metal: a ball or a ring that waves run over, with the picture as
 * what it reflects. The points and normals are worked out here, turned, as
 * the reflection depends on how they face. */
#define AROUND 36
#define ALONG 22

static struct { float p[3], n[3], shine; } metal[ALONG + 1][AROUND + 1];

/* Which way each point of the metal faces, and what the lamp makes of it.
 * `round` when its two ends meet, `poles` when each end is one point. */
static void light_metal(int round, int poles)
{
    float u[3], v[3], n[3], len, w;
    int i, j, k, i0, i1, j0, j1;

    for (j = 0; j <= ALONG; j++)
        for (i = 0; i <= AROUND; i++) {
            i0 = i == 0 ? AROUND - 1 : i - 1;
            i1 = i == AROUND ? 1 : i + 1;
            j0 = j == 0 ? (round ? ALONG - 1 : 0) : j - 1;
            j1 = j == ALONG ? (round ? 1 : ALONG) : j + 1;
            for (k = 0; k < 3; k++) {
                u[k] = metal[j][i1].p[k] - metal[j][i0].p[k];
                v[k] = metal[j1][i].p[k] - metal[j0][i].p[k];
            }
            n[0] = u[1] * v[2] - u[2] * v[1];
            n[1] = u[2] * v[0] - u[0] * v[2];
            n[2] = u[0] * v[1] - u[1] * v[0];
            if (poles && (j == 0 || j == ALONG))        /* a pole has no way round */
                for (k = 0; k < 3; k++) n[k] = metal[j][i].p[k];
            len = (float)sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (len < 1e-5f) {          /* all in one point: straight out */
                for (k = 0; k < 3; k++) n[k] = metal[j][i].p[k];
                len = (float)sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) + 1e-6f;
            }
            for (k = 0; k < 3; k++) metal[j][i].n[k] = n[k] / len;
            /* A lamp up on the left, near the eye. */
            w = metal[j][i].n[0] * -0.36f + metal[j][i].n[1] * 0.48f + metal[j][i].n[2] * 0.80f;
            metal[j][i].shine = w > 0.0f ? (float)pow(w, 60.0) : 0.0f;
        }
}

static void metal_view(void)
{
    float size = V(P_SIZE) * (1.0f + 0.12f * beat) * 0.85f;

    plain_view();
    glScalef(size, size, size);
}

static void draw_metal(float light)
{
    int i, j, k;
    float *n, edge;

    metal_view();
    for (j = 0; j < ALONG; j++) {
        glBegin(GL_TRIANGLE_STRIP);
        for (i = 0; i <= AROUND; i++)
            for (k = 0; k < 2; k++) {
                n = metal[j + k][i].n;
                edge = light * (0.72f + 0.28f * n[1]);
                glColor3f(edge * V(P_RED), edge * V(P_GREEN), edge * V(P_BLUE));
                at_picture(0.5f + 0.48f * n[0], 0.5f + 0.48f * n[1]);
                glVertex3fv(metal[j + k][i].p);
            }
        glEnd();
    }
}

/* The lamp's highlight on the metal, added over it. */
static void draw_shine(float light)
{
    int i, j, k;
    float c;

    metal_view();
    glDisable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    for (j = 0; j < ALONG; j++) {
        for (c = 0.0f, i = 0; i <= AROUND; i++) c += metal[j][i].shine + metal[j + 1][i].shine;
        if (c < 0.02f) continue;
        glBegin(GL_TRIANGLE_STRIP);
        for (i = 0; i <= AROUND; i++)
            for (k = 0; k < 2; k++) {
                c = metal[j + k][i].shine * light;
                glColor3f(c, c, c);
                glVertex3fv(metal[j + k][i].p);
            }
        glEnd();
    }
    glDisable(GL_BLEND);
    glEnable(GL_TEXTURE_2D);
}

/* A train of pictures, each a moment behind the one before on a path that
 * never quite repeats, and its mirror image. After ElectroPaint. */
static void draw_ribbons(float angle, float light)
{
    int n = 10 + (int)(V(P_AMOUNT) * 26.0f + 0.5f), i, side;
    float size = V(P_SIZE) * (1.0f + 0.25f * beat), t, far, dim, h = CUT ? 0.26f : 0.34f;

    for (i = n - 1; i >= 0; i--) {
        t = angle / 60.0f - i * 0.055f;
        far = 0.75f + 0.45f * (float)sin(t * 0.71f);
        dim = light * (1.0f - 0.75f * i / n);
        for (side = 0; side < 2; side++) {
            deep_view();
            if (side) glScalef(-1.0f, 1.0f, 1.0f);
            glRotatef(70.0f * t + 60.0f * (float)sin(t * 0.43f), 0.0f, 0.0f, 1.0f);
            glTranslatef(far, 0.0f, -0.02f * i);
            glRotatef(110.0f * (float)sin(t * 0.57f), 0.0f, 1.0f, 0.0f);
            glRotatef(140.0f * (float)sin(t * 0.37f + 1.0f), 1.0f, 0.0f, 0.0f);
            glScalef(size, size, size);
            wheel(t * 0.16f, dim * 1.0f);
            glBindTexture(GL_TEXTURE_2D, cur->tex);
            picture_quad(0.46f, h);
            glDisable(GL_TEXTURE_2D);
            wheel(t * 0.16f + 0.5f, dim);
            glBegin(GL_LINE_LOOP);
            glVertex2f(-0.46f, -h); glVertex2f(0.46f, -h);
            glVertex2f(0.46f, h);   glVertex2f(-0.46f, h);
            glEnd();
            glEnable(GL_TEXTURE_2D);
        }
    }
}

/* A sheet of rubber: points joined to their neighbours by springs and, more
 * weakly, to where they belong. */
#define RUB_X 24
#define RUB_Y 18

static struct { float d[3], v[3]; } rubber[RUB_Y + 1][RUB_X + 1];

static void poke_parts(float x, float y, float strength);

static void poke(float x, float y, float strength)
{
    float dx, dy, g;
    int i, j;

    if (!(x >= -1.0f && x <= 2.0f && y >= -1.0f && y <= 2.0f)) return;
    if (in_use(PARTICLES)) {
        poke_parts(x, y, strength);
        return;
    }
    if (in_use(INK)) {
        ink_poke(x, y, strength);
        return;
    }
    for (j = 0; j <= RUB_Y; j++)
        for (i = 0; i <= RUB_X; i++) {
            dx = (float)i / RUB_X - x;
            dy = (float)j / RUB_Y - y;
            g = strength * (float)exp(-(dx * dx + dy * dy) * 40.0f);
            rubber[j][i].v[0] -= g * dx * 0.7f;
            rubber[j][i].v[1] -= g * dy * 0.7f;
            rubber[j][i].v[2] -= g * 0.16f;
        }
}

/* The picture as points of light, each on a weak spring to its place. */
static struct { float d[3], v[3]; } part[TINY_H][TINY_W];

static float some(void)         /* -1 to 1; quicker than drand48 */
{
    static unsigned int seed = 12345;

    seed = seed * 1664525u + 1013904223u;
    return (float)(int)(seed >> 16) / 32768.0f - 1.0f;
}

static void burst(float strength)
{
    float x, y, go = 0.034f * strength;
    int i, j;

    for (j = 0; j < TINY_H; j++)
        for (i = 0; i < TINY_W; i++) {
            x = 2.0f * i / TINY_W - 1.0f;
            y = 2.0f * j / TINY_H - 1.0f;
            part[j][i].v[0] += go * (x * 0.8f + some());
            part[j][i].v[1] += go * (y * 0.8f + some());
            part[j][i].v[2] += go * (0.5f + 1.3f * some());
        }
}

static void poke_parts(float x, float y, float strength)
{
    float dx, dy, g;
    int i, j;

    for (j = 0; j < TINY_H; j++)
        for (i = 0; i < TINY_W; i++) {
            dx = (i + 0.5f) / TINY_W - x;
            dy = (j + 0.5f) / TINY_H - y;
            g = dx * dx + dy * dy;
            if (g > 0.04f) continue;
            g = strength * (0.04f - g) * 25.0f;
            part[j][i].v[0] += g * (dx * 0.5f + 0.02f * some());
            part[j][i].v[1] += g * (dy * 0.5f + 0.02f * some());
            part[j][i].v[2] += g * 0.08f * (1.0f + some());
        }
}

/* The amount is how loosely they hang. */
static void move_parts(void)
{
    float home = 0.012f - 0.0095f * V(P_AMOUNT), keep = 0.90f + 0.055f * V(P_AMOUNT), *d, *v;
    int i, j, k;

    for (j = 0; j < TINY_H; j++)
        for (i = 0; i < TINY_W; i++) {
            d = part[j][i].d;
            v = part[j][i].v;
            for (k = 0; k < 3; k++) {
                v[k] = (v[k] - home * d[k]) * keep;
                d[k] += v[k];
                if (d[k] > 4.0f) d[k] = 4.0f;
                else if (d[k] < -4.0f) d[k] = -4.0f;
            }
        }
}

/*
 * A beat goes out as a ring too, from what is near to what is far. Where the
 * last few are now is worked out once for each picture; ring_at() gives how
 * much of them there is at a distance, 1 being the furthest.
 */
#define RINGS   3
#define RING_AT 64

static float ring_age[RINGS], ring_size[RINGS], ring_now[RING_AT + 1];
static int beats = 0;                   /* so far */
static float beating = 0.0f;            /* 1 while they keep coming */

static void move_rings(float dt)
{
    float d, x;
    int i, k, any = 0;

    for (i = 0; i <= RING_AT; i++) ring_now[i] = 0.0f;
    for (k = 0; k < RINGS; k++) {
        if (ring_size[k] <= 0.0f) continue;
        any = 1;
        ring_age[k] += dt;
        d = ring_age[k] / 0.8f;
        if (d > 1.4f) {
            ring_size[k] = 0.0f;
            continue;
        }
        for (i = 0; i <= RING_AT; i++) {
            x = ((float)i / RING_AT - d) / 0.11f;
            if (x > -3.0f && x < 3.0f) ring_now[i] += ring_size[k] * (1.0f - 0.45f * d) * (float)exp(-x * x);
        }
    }
    beating += (any - beating) * (1.0f - (float)exp(-3.0 * dt));
}

static void send_ring(float strength)
{
    int k;

    beats = (beats + 1) & 1023;
    for (k = RINGS - 1; k > 0; k--) {
        ring_age[k] = ring_age[k - 1];
        ring_size[k] = ring_size[k - 1];
    }
    ring_age[0] = 0.0f;
    ring_size[0] = strength;
}

static float ring_at(float d)
{
    return d <= 0.0f ? ring_now[0] : d >= 1.0f ? ring_now[RING_AT] : ring_now[(int)(d * RING_AT + 0.5f)];
}

static void clock_beat(double t);

static void burst_poly(float strength);

static void kick(float strength)
{
    if (!(strength > 0.0f)) return;
    if (strength > 1.0f) strength = 1.0f;
    if (strength > beat) beat = strength;
    send_ring(strength);
    if (in_use(RUBBER)) poke(0.2f + 0.6f * (float)drand48(), 0.2f + 0.6f * (float)drand48(), strength);
    if (in_use(PARTICLES)) burst(strength);
    if (in_use(POLY)) burst_poly(strength);
    if (in_use(MORPH)) next_solid();
    if (in_use(INK)) ink_burst(strength);
    if (in_use(SHATTER)) hit_glass(strength);
    if (midi_beat || now() - midi_heard > 1.0) auto_beats += 1.0f;
    auto_heard = now();
    clock_beat(auto_heard);
}

static void move_rubber(void)
{
    float loose = V(P_AMOUNT), pull = 0.30f - 0.18f * loose, home = 0.030f - 0.024f * loose, keep = 0.92f + 0.065f * loose, f;
    int i, j, k;

    for (j = 0; j <= RUB_Y; j++)
        for (i = 0; i <= RUB_X; i++)
            for (k = 0; k < 3; k++) {
                f = rubber[j][i == 0 ? 0 : i - 1].d[k] + rubber[j][i == RUB_X ? i : i + 1].d[k]
                    + rubber[j == 0 ? 0 : j - 1][i].d[k] + rubber[j == RUB_Y ? j : j + 1][i].d[k] - 4.0f * rubber[j][i].d[k];
                rubber[j][i].v[k] = (rubber[j][i].v[k] + pull * f - home * rubber[j][i].d[k]) * keep;
            }
    for (j = 0; j <= RUB_Y; j++)
        for (i = 0; i <= RUB_X; i++)
            for (k = 0; k < 3; k++) {
                f = rubber[j][i].d[k] + rubber[j][i].v[k];
                rubber[j][i].d[k] = f > 1.2f ? 1.2f : f < -1.2f ? -1.2f : f;
            }
}

static void draw_rubber(float angle, float light)
{
    float a = angle * (float)PI / 180.0f, c, x, y;
    int i, j, k, i0, i1, j0, j1;

    glRotatef(14.0f * (float)sin(a * 0.7f), 0.0f, 1.0f, 0.0f);
    glRotatef(9.0f * (float)sin(a * 0.5f + 1.0f), 1.0f, 0.0f, 0.0f);
    for (j = 0; j < RUB_Y; j++) {
        glBegin(GL_TRIANGLE_STRIP);
        for (i = 0; i <= RUB_X; i++)
            for (k = 1; k >= 0; k--) {
                x = (float)i / RUB_X;
                y = (float)(j + k) / RUB_Y;
                /* Slopes facing the lamp are lighter. */
                i0 = i == 0 ? 0 : i - 1; i1 = i == RUB_X ? i : i + 1;
                j0 = j + k == 0 ? 0 : j + k - 1; j1 = j + k == RUB_Y ? j + k : j + k + 1;
                c = 0.82f + 2.2f * (rubber[j + k][i1].d[2] - rubber[j + k][i0].d[2] - rubber[j1][i].d[2] + rubber[j0][i].d[2]);
                c = light * (c > 1.0f ? 1.0f : c < 0.25f ? 0.25f : c);
                glColor3f(c * V(P_RED), c * V(P_GREEN), c * V(P_BLUE));
                at_picture(x, y);
                glVertex3f((x * 2.0f - 1.0f) * 4.0f / 3.0f + rubber[j + k][i].d[0], (y * 2.0f - 1.0f) * height() + rubber[j + k][i].d[1],
                           rubber[j + k][i].d[2]);
            }
        glEnd();
    }
}

/* A place past the picture's edge, folded back into it. */
static float fold(float x)
{
    return x < 0.0f ? -x : x > 1.0f ? 2.0f - x : x;
}

/* Quiet ones. */

/* The picture over still water that shifts a little. */
#define SHORE (-0.25f)

static void draw_lake(float angle, float light, float wide)
{
    float a = angle * (float)PI / 180.0f, zoom = 1.0f / (V(P_SIZE) < 1.0f ? 1.0f : V(P_SIZE));
    float across = zoom * (wide < WIDE ? 1.0f : WIDE / wide), high, low, p, y, t, dim, move, x;
    float chop = 0.004f + 0.05f * V(P_AMOUNT) + 0.05f * beat;
    int i, j, k;

    if (across > 1.0f) across = 1.0f;
    /* What is above the shore, in shape: the width shows `across` of it. */
    high = across * (1.0f - SHORE) * 0.5f * (CUT ? WIDE : 4.0f / 3.0f) / wide;
    if (high > 0.95f) high = 0.95f;
    low = 0.5f - high * 0.5f;
    onto(WIDE);
    flat_view();
    glBegin(GL_QUADS);
    at_picture(0.5f - across * 0.5f, low);        glVertex2f(-1.0f, SHORE);
    at_picture(0.5f + across * 0.5f, low);        glVertex2f(1.0f, SHORE);
    at_picture(0.5f + across * 0.5f, low + high); glVertex2f(1.0f, 1.0f);
    at_picture(0.5f - across * 0.5f, low + high); glVertex2f(-1.0f, 1.0f);
    glEnd();
    for (j = 0; j < 36; j++) {
        glBegin(GL_TRIANGLE_STRIP);
        for (i = 0; i <= 10; i++)
            for (k = 0; k < 2; k++) {
                p = (j + k) / 36.0f;
                p *= p;                 /* finer towards the shore, as far off */
                x = i / 10.0f;
                y = SHORE + (-1.0f - SHORE) * p;
                move = chop * (0.15f + p) * (float)(sin(16.0 / (p + 0.2) + a * 1.7 + x * 2.0) + 0.6 * sin(23.0 / (p + 0.25) - a * 1.1 - x * 5.0));
                t = low + high * fold(1.15f * p * (1.0f + SHORE) / (1.0f - SHORE) + move * 0.8f + 0.01f);
                dim = light * (0.70f - 0.45f * p) * (1.0f + 5.0f * move);
                if (dim < 0.0f) dim = 0.0f;
                glColor3f(0.75f * dim * V(P_RED), 0.88f * dim * V(P_GREEN), dim * V(P_BLUE));
                at_picture(fold(0.5f + (x - 0.5f) * across + move * 0.5f), t);
                glVertex2f(x * 2.0f - 1.0f, y);
            }
        glEnd();
    }
}

/* Curtains of light. The picture gives them their colours. */
static void draw_aurora(float angle, float light)
{
    float a = angle * (float)PI / 180.0f * 0.5f, x, sway, base, high, c;
    static float up[4] = { -0.06f, 0.0f, 0.35f, 1.0f }, glow[4] = { 0.0f, 1.0f, 0.45f, 0.0f };
    int n = 2 + (int)(V(P_AMOUNT) * 3.0f + 0.5f), i, j, k, m, pass;

    light *= 1.0f + 0.7f * beat;
    onto(WIDE);
    flat_view();
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    for (pass = 0; pass < 2; pass++) {
        /* Some light of their own, so that a dark picture has curtains too. */
        if (pass == 0) glDisable(GL_TEXTURE_2D);
        else glEnable(GL_TEXTURE_2D);
        for (m = 0; m < n; m++)
            for (k = 0; k < 3; k++) {
                glBegin(GL_TRIANGLE_STRIP);
                for (i = 0; i <= 40; i++) {
                    x = i / 40.0f;
                    sway = (float)(sin(x * 5.0 + a * 0.9 + m * 2.1) + 0.5 * sin(x * 11.0 - a * 1.3 + m));
                    base = -0.55f + 0.32f * m + 0.13f * sway;
                    high = V(P_SIZE) * (0.75f + 0.25f * (float)sin(x * 7.0 - a * 0.7 + m * 1.3)) * (1.0f + 0.45f * beat);
                    c = light * (pass ? 0.9f : 0.22f) * (0.55f + 0.45f * (float)sin(x * 13.0 + a * 1.9 + m * 4.0 + 2.0 * sway)) * (1.0f - 0.15f * m);
                    for (j = 0; j < 2; j++) {
                        wheel(0.36f + 0.11f * m + 0.17f * up[k + j] + 0.03f * sway, c * glow[k + j]);
                        at_picture(fold(x + 0.03f * sway), 0.25f + 0.12f * m + 0.12f * up[k + j]);
                        glVertex2f(x * 2.2f - 1.1f + 0.05f * sway, base + high * up[k + j]);
                    }
                }
                glEnd();
            }
    }
    glDisable(GL_BLEND);
}

/* Deep blue to purple, as every backdrop was. */
static void draw_backdrop(void)
{
    float c = V(P_BACKDROP);

    flat_view();
    glDisable(GL_TEXTURE_2D);
    glBegin(GL_QUADS);
    glColor3f(0.45f * c, 0.10f * c, 0.55f * c); glVertex2f(-1.0f, -1.0f);
    glColor3f(0.30f * c, 0.08f * c, 0.60f * c); glVertex2f(1.0f, -1.0f);
    glColor3f(0.00f, 0.02f * c, 0.20f * c);     glVertex2f(1.0f, 1.0f);
    glColor3f(0.02f * c, 0.00f, 0.12f * c);     glVertex2f(-1.0f, 1.0f);
    glEnd();
    glEnable(GL_TEXTURE_2D);
}

/* The aurora out of tex_half, over what is there. */
static void draw_half(float light)
{
    float s = (float)(win_w / 2) / half_w, t = (float)(win_h / 2) / half_h;

    flat_view();
    glBindTexture(GL_TEXTURE_2D, tex_half);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glColor3f(light, light, light);
    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 0.0f); glVertex2f(-1.0f, -1.0f);
    glTexCoord2f(s, 0.0f);    glVertex2f(1.0f, -1.0f);
    glTexCoord2f(s, t);       glVertex2f(1.0f, 1.0f);
    glTexCoord2f(0.0f, t);    glVertex2f(-1.0f, 1.0f);
    glEnd();
    glDisable(GL_BLEND);
}

/* ---- The past: the last two seconds of the video, every picture a texture.
 * The O2 has no texture memory of its own to run out of: textures are in main
 * memory, and 16 MB of moving video goes in there beside everything else. */
#define PAST 64
#define PAST_SIZE 256

/* Of what goes into each node, and the video's. */
static GLuint past_tex[NODES + 1][PAST];
static int past_last[NODES + 1], past_count[NODES + 1], past_from = NODES;

static int uses_past(int shape)
{
    return shape == SLITS || shape == BLOCK;
}

/* The picture as it was `age` pictures ago, or the oldest there is. */
static void bind_past(int age)
{
    if (age < 0) age = 0;
    if (age >= past_count[past_from]) age = past_count[past_from] - 1;
    glBindTexture(GL_TEXTURE_2D, past_tex[past_from][(past_last[past_from] + PAST - age) % PAST]);
}

/* What was just drawn, PAST_SIZE square, is the newest of n's. */
static void take_past(int n)
{
    int i, w, h;

    past_due[n] = 0.0f;
    past_last[n] = (past_last[n] + 1) % PAST;
    if (past_count[n] < PAST) past_count[n]++;
    if (past_tex[n][0] == 0) for (i = 0; i < PAST; i++) past_tex[n][i] = make_texture(PAST_SIZE, PAST_SIZE, &w, &h);
    glReadBuffer(target);
    glBindTexture(GL_TEXTURE_2D, past_tex[n][past_last[n]]);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, PAST_SIZE, PAST_SIZE);
}

/* Take the newest picture in, 30 times a second at most, the board's fields
 * being 60. It is drawn small and copied, all of it on the graphics side. */
static void keep_past(void)
{
    int k = hd && field[HD].have ? HD : newest;

    if (!field[k].have || (past_count[NODES] > 0 && (!past_new || past_due[NODES] < 1.9f))) return;
    if (win_w < PAST_SIZE || win_h < PAST_SIZE) return;
    past_new = 0;
    cur = &field[k];
    cur_line = 0.0f;
    glViewport(0, 0, PAST_SIZE, PAST_SIZE);
    flat_view();
    onto(WIDE);
    glDisable(GL_BLEND);
    glEnable(GL_TEXTURE_2D);
    glColor3f(1.0f, 1.0f, 1.0f);
    glBindTexture(GL_TEXTURE_2D, cur->tex);
    picture_quad(1.0f, 1.0f);
    take_past(NODES);
    glViewport(0, 0, win_w, win_h);
}

static void tint(float light)
{
    glColor3f(light * V(P_RED), light * V(P_GREEN), light * V(P_BLUE));
}

/* Back and forth between 0 and 1. */
static float there_and_back(float x)
{
    x = (float)fmod(x, 2.0);
    return fold(x < 0.0f ? x + 2.0f : x);
}

/* Every line of the picture from another moment: what moves bends. The
 * moments roll through the picture; the amount is how far back they go. */
#define SLIT_ROWS 96

static void draw_slits(float angle, float light, float wide)
{
    float shape = CUT ? WIDE : 4.0f / 3.0f, size = V(P_SIZE), across = wide < shape ? wide / shape : 1.0f, a, b, t0, t1;
    float back = V(P_AMOUNT) * (PAST - 1);
    int i;

    flat_view();
    glScalef(size, size, 1.0f);
    tint(light);
    a = 0.5f - 0.5f * across;
    b = 0.5f + 0.5f * across;
    for (i = 0; i < SLIT_ROWS; i++) {
        t0 = (float)i / SLIT_ROWS;
        t1 = (float)(i + 1) / SLIT_ROWS;
        bind_past((int)(there_and_back(1.0f - t0 + angle / 720.0f + 0.22f * beat * (float)sin(t0 * 15.0)) * back + 0.5f));
        glBegin(GL_QUADS);
        glTexCoord2f(a, t0); glVertex2f(-1.0f, 2.0f * t0 - 1.0f);
        glTexCoord2f(b, t0); glVertex2f(1.0f, 2.0f * t0 - 1.0f);
        glTexCoord2f(b, t1); glVertex2f(1.0f, 2.0f * t1 - 1.0f);
        glTexCoord2f(a, t1); glVertex2f(-1.0f, 2.0f * t1 - 1.0f);
        glEnd();
    }
}

/* The video as a solid: now in front, two seconds ago at the back, and along
 * the sides what each edge of the picture showed in between. The amount is
 * how long the block is; a beat stretches it. */
static void draw_block(float angle, float light)
{
    float w = CUT ? 0.96f : 0.8f, h = CUT ? 0.54f : 0.6f, size = V(P_SIZE) * 0.95f;
    float half = (0.15f + 0.95f * V(P_AMOUNT)) * (1.0f + 0.6f * beat), z0, z1, e = 0.004f;
    int slices = past_count[past_from] > 1 ? past_count[past_from] - 1 : 1, i;

    plain_view();
    glTranslatef(0.0f, 0.0f, -0.6f);
    turn_view();
    glScalef(size, size, size);
    glRotatef(24.0f + 8.0f * (float)sin(angle * PI / 410.0), 1.0f, 0.0f, 0.0f);
    glRotatef(52.0f * (float)sin(angle * PI / 360.0), 0.0f, 1.0f, 0.0f);   /* the live side stays in view */
    bind_past(0);
    tint(light);
    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 0.0f); glVertex3f(-w, -h, half);
    glTexCoord2f(1.0f, 0.0f); glVertex3f(w, -h, half);
    glTexCoord2f(1.0f, 1.0f); glVertex3f(w, h, half);
    glTexCoord2f(0.0f, 1.0f); glVertex3f(-w, h, half);
    glEnd();
    bind_past(PAST);
    tint(light * 0.8f);
    glBegin(GL_QUADS);
    glTexCoord2f(1.0f, 0.0f); glVertex3f(w, -h, -half);
    glTexCoord2f(0.0f, 0.0f); glVertex3f(-w, -h, -half);
    glTexCoord2f(0.0f, 1.0f); glVertex3f(-w, h, -half);
    glTexCoord2f(1.0f, 1.0f); glVertex3f(w, h, -half);
    glEnd();
    for (i = 0; i < slices; i++) {
        z0 = half - 2.0f * half * i / slices;
        z1 = half - 2.0f * half * (i + 1) / slices;
        bind_past(i);
        glBegin(GL_QUADS);
        tint(light * 0.85f);
        glTexCoord2f(1.0f - e, 0.0f); glVertex3f(w, -h, z0);
        glTexCoord2f(1.0f - e, 0.0f); glVertex3f(w, -h, z1);
        glTexCoord2f(1.0f - e, 1.0f); glVertex3f(w, h, z1);
        glTexCoord2f(1.0f - e, 1.0f); glVertex3f(w, h, z0);
        glTexCoord2f(e, 0.0f); glVertex3f(-w, -h, z1);
        glTexCoord2f(e, 0.0f); glVertex3f(-w, -h, z0);
        glTexCoord2f(e, 1.0f); glVertex3f(-w, h, z0);
        glTexCoord2f(e, 1.0f); glVertex3f(-w, h, z1);
        tint(light);
        glTexCoord2f(0.0f, 1.0f - e); glVertex3f(-w, h, z0);
        glTexCoord2f(1.0f, 1.0f - e); glVertex3f(w, h, z0);
        glTexCoord2f(1.0f, 1.0f - e); glVertex3f(w, h, z1);
        glTexCoord2f(0.0f, 1.0f - e); glVertex3f(-w, h, z1);
        tint(light * 0.6f);
        glTexCoord2f(0.0f, e); glVertex3f(-w, -h, z1);
        glTexCoord2f(1.0f, e); glVertex3f(w, -h, z1);
        glTexCoord2f(1.0f, e); glVertex3f(w, -h, z0);
        glTexCoord2f(0.0f, e); glVertex3f(-w, -h, z0);
        glEnd();
    }
}

/* The picture in 3072 lights, the bright ones nearer. */
static void draw_particles(float angle, float light)
{
    static float most = 0.0f;
    float a = angle * (float)PI / 180.0f, size = V(P_SIZE), loose = V(P_AMOUNT), px[TINY_W], py[TINY_H], wx[TINY_W], wy[TINY_H];
    float range[2], big, x, y, z, u, c, e, red, green, blue;
    int col[TINY_W], line[TINY_H], i, j;
    unsigned char *from;

    if (most == 0.0f) {
        range[0] = range[1] = 1.0f;
        glGetFloatv(GL_POINT_SIZE_RANGE, range);
        most = range[1] < 1.0f ? 1.0f : range[1];
    }
    for (i = 0; i < TINY_W; i++) {
        x = (i + 0.5f) / TINY_W;
        px[i] = (x * 2.0f - 1.0f) * 4.0f / 3.0f;
        wx[i] = 0.10f * loose * (float)sin(x * 8.0 + a * 1.3);
        u = 0.5f;
        in_picture(&x, &u);
        col[i] = x <= 0.0f ? 0 : x >= 0.999f ? TINY_W - 1 : (int)(x * TINY_W);
    }
    for (j = 0; j < TINY_H; j++) {
        y = (j + 0.5f) / TINY_H;
        py[j] = (y * 2.0f - 1.0f) * height();
        wy[j] = 0.10f * loose * (float)sin(y * 7.0 - a * 0.9);
        u = 0.5f;
        in_picture(&u, &y);
        line[j] = y <= 0.0f ? 0 : y >= 0.999f ? TINY_H - 1 : (int)(y * TINY_H);
    }
    deep_view();
    glScalef(size, size, size);
    glRotatef(28.0f * (float)sin(a * 0.5), 0.0f, 1.0f, 0.0f);
    glRotatef(12.0f * (float)sin(a * 0.37 + 1.0), 1.0f, 0.0f, 0.0f);
    red = light * V(P_RED) * (1.0f + 0.5f * beat) / 255.0f;
    green = light * V(P_GREEN) * (1.0f + 0.5f * beat) / 255.0f;
    blue = light * V(P_BLUE) * (1.0f + 0.5f * beat) / 255.0f;
    glDisable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    big = size * (rough ? GLOW_H : win_h) / 80.0f;
    if (big < 1.0f) big = 1.0f;
    if (big <= most) {
        glPointSize(big);
        glBegin(GL_POINTS);
    } else {
        glBegin(GL_QUADS);
    }
    e = 0.016f;
    for (j = 0; j < TINY_H; j++)
        for (i = 0; i < TINY_W; i++) {
            from = tiny[line[j]][col[i]];
            c = (from[0] + 2 * from[1] + from[2]) / 1020.0f;
            x = px[i] + part[j][i].d[0];
            y = py[j] + part[j][i].d[1];
            z = part[j][i].d[2] + wx[i] + wy[j] + 0.45f * loose * (c - 0.5f);
            glColor3f(from[0] * red, from[1] * green, from[2] * blue);
            if (big <= most) {
                glVertex3f(x, y, z);
            } else {
                glVertex3f(x - e, y - e, z);
                glVertex3f(x + e, y - e, z);
                glVertex3f(x + e, y + e, z);
                glVertex3f(x - e, y + e, z);
            }
        }
    glEnd();
    glEnable(GL_TEXTURE_2D);
}

/* After the look of ElectroPaint, David Tristram's screensaver; none of its
 * code is here. A fan of flat blades, each doing what the one before it did a
 * moment ago, and the same again in a mirror. The colours are taken from a
 * spot wandering over the picture. The amount is how many and how far apart;
 * a beat throws them open. */
#define BLADES 64

static void draw_blades(float angle, float light)
{
    float a = angle * (float)PI / 90.0f, size = V(P_SIZE) * (1.0f + 0.15f * beat), wider = V(P_AMOUNT);
    float gap = 0.05f + 0.07f * wider, turn[BLADES], u, s, t, c, most, red, green, blue, far, len, w;
    int n = 20 + (int)(wider * (BLADES - 20)), i, k, side;
    unsigned char *from;

    turn[0] = 40.0f * a * 0.35f;
    for (i = 1; i < n; i++) {
        u = a - i * gap;
        turn[i] = turn[i - 1] + (9.0f + 14.0f * (float)sin(u * 0.31)) * (1.0f + 1.2f * beat);
    }
    deep_view();
    glScalef(size, size, size);
    glRotatef(20.0f * (float)sin(a * 0.13), 1.0f, 0.0f, 0.0f);
    glRotatef(25.0f * (float)sin(a * 0.17), 0.0f, 1.0f, 0.0f);
    glDisable(GL_TEXTURE_2D);
    /* From the back, so that the newest lies on top. */
    for (i = n - 1; i >= 0; i--) {
        u = a - i * gap;
        s = 0.5f + 0.46f * (float)sin(u * 0.43);
        t = 0.5f + 0.46f * (float)sin(u * 0.61 + 1.0);
        in_picture(&s, &t);
        k = (int)(t * TINY_H);
        k = k < 0 ? 0 : k >= TINY_H ? TINY_H - 1 : k;
        from = tiny[k][(int)(s * TINY_W) < 0 ? 0 : (int)(s * TINY_W) >= TINY_W ? TINY_W - 1 : (int)(s * TINY_W)];
        /* Pure and bright, whatever the picture's own light. */
        c = (from[0] + from[1] + from[2]) / 3.0f;
        red = c + (from[0] - c) * 1.9f;
        green = c + (from[1] - c) * 1.9f;
        blue = c + (from[2] - c) * 1.9f;
        red = red < 0.0f ? 0.0f : red;
        green = green < 0.0f ? 0.0f : green;
        blue = blue < 0.0f ? 0.0f : blue;
        most = red > green ? red : green;
        most = blue > most ? blue : most;
        c = light * (0.55f + 0.45f * most / 255.0f) * (1.0f - 0.6f * i / n) / (most < 24.0f ? 24.0f : most);
        red *= c * V(P_RED);
        green *= c * V(P_GREEN);
        blue *= c * V(P_BLUE);
        far = 0.42f + 0.34f * (float)sin(u * 0.53) + 0.25f * beat;
        len = 0.42f + 0.22f * (float)sin(u * 0.37 + 2.0);
        w = 0.10f + 0.07f * (float)sin(u * 0.71 + 0.5);
        for (side = 0; side < 2; side++) {
            glPushMatrix();
            if (side) glScalef(-1.0f, 1.0f, 1.0f);
            glTranslatef(0.0f, 0.0f, 0.4f - 1.6f * i / n);
            glRotatef(turn[i], 0.0f, 0.0f, 1.0f);
            glTranslatef(far, 0.0f, 0.0f);
            glRotatef(80.0f * (float)sin(u * 0.47), 1.0f, 0.0f, 0.0f);
            glRotatef(60.0f * (float)sin(u * 0.29 + 1.5), 0.0f, 1.0f, 0.0f);
            glRotatef(70.0f * (float)sin(u * 0.23), 0.0f, 0.0f, 1.0f);
            for (k = 0; k < 2; k++) {
                if (k == 0) glColor3f(red, green, blue);
                else glColor3f(0.35f * light + 0.65f * red, 0.35f * light + 0.65f * green, 0.35f * light + 0.65f * blue);
                glBegin(k == 0 ? GL_QUADS : GL_LINE_LOOP);
                glVertex2f(-len, -w);
                glVertex2f(len, -w);
                glVertex2f(len, w);
                glVertex2f(-len, w);
                glEnd();
            }
            glPopMatrix();
        }
    }
    glEnable(GL_TEXTURE_2D);
}

/* What the picture did across its width, as a mesh that rolls away: the
 * newest reading in front, the oldest far off. Bright columns stand higher,
 * and those where something moves higher still. The speed is how fast it
 * rolls, the amount how high it stands; a beat sends a ridge down it. While
 * levels of sound come in, they are most of it. */
#define MESH_X 44
#define MESH_Z 36

static float mesh[MESH_Z + 1][MESH_X + 1];
static int mesh_front = 0;      /* the newest row; the older ones follow it */

/*
 * Lines with soft edges, which the O2 draws as fast as others. They are
 * tested against the depth but leave none, or their edges would hide what
 * comes next, and are taken as a little nearer than the surface they lie on,
 * whichever way it slopes. Returns whether the shape was being added to what is there, for end_lines.
 */
static int fine_lines(void)
{
    int add = glIsEnabled(GL_BLEND);

    glEnable(GL_LINE_SMOOTH);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, add ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glDepthRange(0.0, 0.9985);
    return add;
}

static void end_lines(int add)
{
    glDepthRange(0.0, 1.0);
    glDepthMask(GL_TRUE);
    glDisable(GL_LINE_SMOOTH);
    glBlendFunc(GL_ONE, GL_ONE);
    if (!add) glDisable(GL_BLEND);
}

/* Blue, cyan, green, yellow, red, and white at the top. */
static void by_height(float h, float c)
{
    static float ramp[7][3] = {
        { 0.10f, 0.15f, 0.85f }, { 0.0f, 0.65f, 1.0f }, { 0.0f, 0.95f, 0.45f }, { 0.75f, 1.0f, 0.0f },
        { 1.0f, 0.60f, 0.0f }, { 1.0f, 0.12f, 0.05f }, { 1.0f, 1.0f, 1.0f }
    };
    int i;

    h = h < 0.0f ? 0.0f : h > 0.999f ? 5.994f : h * 6.0f;
    i = (int)h;
    h -= i;
    glColor3f(c * V(P_RED) * (ramp[i][0] + (ramp[i + 1][0] - ramp[i][0]) * h),
              c * V(P_GREEN) * (ramp[i][1] + (ramp[i + 1][1] - ramp[i][1]) * h),
              c * V(P_BLUE) * (ramp[i][2] + (ramp[i + 1][2] - ramp[i][2]) * h));
}

static void read_mesh(void)
{
    static unsigned char seen[NODES + 1][TINY_H][TINY_W];
    int sound = bands > 0 && now() - band_time < 1.0;
    float bright[MESH_X + 1], moved[MESH_X + 1], s, t, low = 1.0f, high = 0.0f, to, *old = mesh[mesh_front], *row;
    unsigned char *c;
    int i, j, k, v, sum, change;

    for (i = 0; i <= MESH_X; i++) {
        s = (float)i / MESH_X;
        t = 0.5f;
        in_picture(&s, &t);
        k = (int)(s * TINY_W);
        k = k < 0 ? 0 : k >= TINY_W ? TINY_W - 1 : k;
        sum = change = 0;
        for (j = 7; j < TINY_H - 7; j++) {      /* clear of a letterbox */
            c = tiny[j][k];
            v = (c[0] + 2 * c[1] + c[2]) >> 2;
            sum += v;
            change += v > seen[tiny_from][j][k] ? v - seen[tiny_from][j][k] : seen[tiny_from][j][k] - v;
        }
        bright[i] = sum / (255.0f * (TINY_H - 14));
        moved[i] = change / (255.0f * (TINY_H - 14));
        if (bright[i] < low) low = bright[i];
        if (bright[i] > high) high = bright[i];
    }
    for (j = 0; j < TINY_H; j++)
        for (i = 0; i < TINY_W; i++) {
            c = tiny[j][i];
            seen[tiny_from][j][i] = (unsigned char)((c[0] + 2 * c[1] + c[2]) >> 2);
        }
    if (high - low < 0.15f) high = low + 0.15f;         /* a plain picture stays flat */
    mesh_front = (mesh_front + MESH_Z) % (MESH_Z + 1);
    row = mesh[mesh_front];
    for (i = 0; i <= MESH_X; i++) {
        to = (bright[i] - low) / (high - low);
        to = 0.55f * to * to + 5.0f * moved[i];
        if (sound) to = 0.25f * to + 0.85f * band_at((float)i / MESH_X);
        to += 0.45f * beat * (0.6f + 0.4f * (float)sin(i * 1.9));
        if (to > 1.0f) to = 1.0f;
        row[i] = old[i] + (to - old[i]) * 0.55f;
    }
}

/* The view of a camera low over a mesh; the size is how near it brings it. */
static void over_view(void)
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspective(held_in(45.0f * lens() / (V(P_SIZE) < 0.5f ? 0.5f : V(P_SIZE)), 5.0f, 120.0f), (double)win_w / win_h, 0.1, 40.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    /* It goes on ahead, so it looks about, but not back. */
    glRotatef(held_in(V(P_ROTX), -20.0f, 30.0f), 1.0f, 0.0f, 0.0f);
    glRotatef(held_in(V(P_ROTY), -50.0f, 50.0f), 0.0f, 1.0f, 0.0f);
}

/* How far apart the rows are for the camera that goes over them. */
#define OVER_STEP 0.12f

static void draw_mesh(float angle, float light)
{
    static float last = 0.0f, due = 0.0f, pulse[MESH_X + 1];
    float a = angle * (float)PI / 180.0f, size = V(P_SIZE), tall = 0.15f + 1.5f * V(P_AMOUNT);
    float x[MESH_X + 1], z0, z1, c, d, r0, r1, live[MESH_X + 1], n, m, *near, *far;
    int i, j, k, add = 0, view = (int)SET(P_VIEW), over = view >= OVER;

    hear();
    due += (float)fabs(angle - last) / (over ? 6.0f : 2.4f);
    last = angle;
    if (due > 4.0f) due = 4.0f;
    for (; due >= 1.0f; due -= 1.0f) read_mesh();
    for (i = 0; i <= MESH_X; i++) x[i] = (2.0f * i / MESH_X - 1.0f) * 1.75f;
    if (over) {
        /* What is heard comes out of the dark; so that it is seen at once,
         * all the land rises and falls with it too. */
        for (i = 0; i <= MESH_X; i++) {
            x[i] *= 1.35f * 0.75f * win_w / win_h;
            pulse[i] += (mesh[mesh_front][i] - pulse[i]) * (rough ? 0.0f : 0.3f);
            live[i] = (0.55f + 0.85f * pulse[i]) * (1.0f + 0.35f * beat);
        }
        over_view();
        glRotatef(24.0f, 1.0f, 0.0f, 0.0f);
        glTranslatef(0.0f, -(1.2f * tall + 0.4f), 0.0f);
    } else {
        for (i = 0; i <= MESH_X; i++) live[i] = 1.0f + 0.35f * beat;
        if (view == STILL) a = 0.0f;
        deep_view();
        glTranslatef(0.0f, -0.35f, 0.1f);
        glScalef(size, size, size);
        glRotatef(24.0f + 5.0f * (float)sin(a * 0.21), 1.0f, 0.0f, 0.0f);
        glRotatef(20.0f * (float)sin(a * 0.15), 0.0f, 1.0f, 0.0f);
    }
    glDisable(GL_TEXTURE_2D);
    /* All of it dark first, so that it hides what is behind, then the lines;
     * the glow does without those along the way. */
    for (k = 0; k < 3; k++) {
        if (k == 1) add = fine_lines();
        if (k == 1 && rough) continue;
        for (j = MESH_Z - 1; j >= 0; j--) {
            near = mesh[(mesh_front + j) % (MESH_Z + 1)];
            far = mesh[(mesh_front + j + 1) % (MESH_Z + 1)];
            z0 = 1.1f - (j + due) * 0.105f;
            z1 = z0 - 0.105f;
            c = (j + due) / (MESH_Z + 0.5f);
            if (over) {
                z0 = -(MESH_Z - j - due) * OVER_STEP;
                z1 = z0 + OVER_STEP;           /* the older row is the nearer */
                c = c > 1.0f ? 0.0f : 1.0f - c;
            }
            r0 = ring_at(c);
            r1 = ring_at(over ? c - 1.0f / MESH_Z : c + 1.0f / MESH_Z);
            c = light * (1.0f - c * c) * (1.0f + 1.2f * r0);
            r0 *= 0.22f;
            r1 *= 0.22f;
            d = (k == 0 ? 0.16f : 0.7f) * c;
            if (k == 2) {
                glBegin(GL_LINE_STRIP);
                for (i = 0; i <= MESH_X; i++) {
                    n = near[i] * live[i] + r0;
                    by_height(n, c);
                    glVertex3f(x[i], n * tall, z0);
                }
                glEnd();
                continue;
            }
            glBegin(k == 0 ? GL_TRIANGLE_STRIP : GL_LINES);
            for (i = 0; i <= MESH_X; i += k + 1) {
                m = far[i] * live[i] + r1;
                n = near[i] * live[i] + r0;
                by_height(m, d);
                glVertex3f(x[i], m * tall, z1);
                by_height(n, d);
                glVertex3f(x[i], n * tall, z0);
            }
            glEnd();
        }
    }
    end_lines(add);
    glEnable(GL_TEXTURE_2D);
}

/* The picture itself as a mesh: every crossing stands as high as the picture
 * is bright there, and has its colour. The amount is how high; a beat lifts
 * it. */
#define NET_X 52
#define NET_Y 34

static struct { float x, y, z, c[3]; } net[NET_Y + 1][NET_X + 1];

/* The small picture between its points: colours from 0 to 1. */
static void tiny_at(float s, float t, float *c)
{
    unsigned char *a, *b;
    int i, j, k;

    in_picture(&s, &t);
    s = s * TINY_W - 0.5f;
    t = t * TINY_H - 0.5f;
    s = s < 0.0f ? 0.0f : s > TINY_W - 1.01f ? TINY_W - 1.01f : s;
    t = t < 0.0f ? 0.0f : t > TINY_H - 1.01f ? TINY_H - 1.01f : t;
    i = (int)s;
    j = (int)t;
    s -= i;
    t -= j;
    a = tiny[j][i];
    b = tiny[j + 1][i];
    for (k = 0; k < 3; k++)
        c[k] = ((a[k] * (1.0f - s) + a[k + 3] * s) * (1.0f - t) + (b[k] * (1.0f - s) + b[k + 3] * s) * t) / 255.0f;
}

/* The rows as they lie: on Fly over the picture comes again and again, every
 * other time turned over, so that its edges meet. */
#define NET_FAR 46

static struct { int row; float y, light, far; } lie[NET_FAR + 1];

static void net_point(int j, int i, float c, float least)
{
    int k = lie[j].row;
    float *n = net[k][i].c, x, y, w = lie[j].far;

    if (w < 0.0f) {                     /* from the middle, near enough */
        x = net[k][i].x < 0.0f ? -net[k][i].x : net[k][i].x;
        y = lie[j].y < 0.0f ? -lie[j].y : lie[j].y;
        w = (x > y ? x + 0.4f * y : y + 0.4f * x) * 0.65f;
    }
    w = ring_at(w);
    c *= lie[j].light * (1.0f + 1.2f * w);
    glColor3f(c * V(P_RED) * (least + n[0]), c * V(P_GREEN) * (least + n[1]), c * V(P_BLUE) * (least + n[2]));
    glVertex3f(net[k][i].x, lie[j].y, net[k][i].z + (0.05f + 0.28f * V(P_AMOUNT)) * w);
}

/* Up to NET_FAR rows from just ahead into the dark, seen by a camera that
 * looks one way and goes on over them. */
static int over_net(float angle, float tall)
{
    float gone = angle * 0.12f, step = 2.0f * height() / NET_Y * 1.7f, d;
    int first = (int)floor(gone), j, k;

    for (j = 0; j <= NET_FAR; j++) {
        k = (first + j) % (2 * NET_Y);
        if (k < 0) k += 2 * NET_Y;
        lie[j].row = k > NET_Y ? 2 * NET_Y - k : k;
        lie[j].y = (j - (gone - first)) * step;
        d = lie[j].y / ((NET_FAR - 1) * step);
        d = d < 0.0f ? 0.0f : d > 1.0f ? 1.0f : d;
        lie[j].light = 1.0f - d * d;
        lie[j].far = d;
    }
    over_view();
    glRotatef(-66.0f, 1.0f, 0.0f, 0.0f);
    glTranslatef(0.0f, 0.0f, -(0.85f * tall + 0.45f));
    glScalef(1.7f * 0.75f * win_w / win_h, 1.0f, 1.0f);
    return NET_FAR;
}


static void draw_net(float angle, float light)
{
    static float high[NET_Y + 3][NET_X + 3];
    float a = angle * (float)PI / 180.0f, size = V(P_SIZE), tall = (0.10f + 1.1f * V(P_AMOUNT)) * (1.0f + 0.6f * beat), h;
    int i, j, add, view = (int)SET(P_VIEW), rows = NET_Y;

    for (j = 0; j <= NET_Y; j++)
        for (i = 0; i <= NET_X; i++) {
            tiny_at((float)i / NET_X, (float)j / NET_Y, net[j][i].c);
            high[j + 1][i + 1] = 0.30f * net[j][i].c[0] + 0.59f * net[j][i].c[1] + 0.11f * net[j][i].c[2];
            net[j][i].x = (2.0f * i / NET_X - 1.0f) * 4.0f / 3.0f;
            net[j][i].y = (2.0f * j / NET_Y - 1.0f) * height();
        }
    /* Each height with its neighbours', for slopes instead of steps. */
    for (j = 0; j <= NET_Y; j++) {
        high[j + 1][0] = high[j + 1][1];
        high[j + 1][NET_X + 2] = high[j + 1][NET_X + 1];
    }
    memcpy(high[0], high[1], sizeof high[0]);
    memcpy(high[NET_Y + 2], high[NET_Y + 1], sizeof high[0]);
    for (j = 0; j <= NET_Y; j++)
        for (i = 0; i <= NET_X; i++) {
            h = 4.0f * high[j + 1][i + 1] + 2.0f * (high[j][i + 1] + high[j + 2][i + 1] + high[j + 1][i] + high[j + 1][i + 2])
              + high[j][i] + high[j][i + 2] + high[j + 2][i] + high[j + 2][i + 2];
            h *= tall / 16.0f;
            /* It follows a little late, or noise would make it shiver. */
            net[j][i].z += (h - net[j][i].z) * (rough ? 0.0f : 0.4f);
        }
    if (view >= OVER) {
        rows = over_net(angle, tall);
    } else {
        for (j = 0; j <= NET_Y; j++) {
            lie[j].row = j;
            lie[j].y = net[j][0].y;
            lie[j].light = 1.0f;
            lie[j].far = -1.0f;
        }
        if (view == STILL) a = 0.0f;
        deep_view();
        glScalef(size, size, size);
        glRotatef(-44.0f + 8.0f * (float)sin(a * 0.31), 1.0f, 0.0f, 0.0f);
        glRotatef(24.0f * (float)sin(a * 0.4), 0.0f, 0.0f, 1.0f);
        glTranslatef(0.0f, 0.0f, -0.35f * tall);
    }
    glDisable(GL_TEXTURE_2D);
    /* All of it dark first, to hide what is behind; then the lines. */
    for (j = rows - 1; j >= 0; j--) {
        glBegin(GL_TRIANGLE_STRIP);
        for (i = 0; i <= NET_X; i++) {
            net_point(j + 1, i, 0.22f * light, 0.0f);
            net_point(j, i, 0.22f * light, 0.0f);
        }
        glEnd();
    }
    add = fine_lines();
    if (!rough)
        for (i = 0; i <= NET_X; i += 2) {
            glBegin(GL_LINE_STRIP);
            for (j = rows; j >= 0; j--) net_point(j, i, 0.8f * light, 0.10f);
            glEnd();
        }
    for (j = rows; j >= 0; j--) {
        glBegin(GL_LINE_STRIP);
        for (i = 0; i <= NET_X; i++) net_point(j, i, 1.15f * light, 0.10f);
        glEnd();
    }
    end_lines(add);
    glEnable(GL_TEXTURE_2D);
}

/* ------------------------------------------------- city, titles, morph */

/*
 * City: blocks on a grid with a street down the middle. A tower is as high as
 * the note of its column is loud or, without sound, as the picture is bright
 * there. The fronts are one great screen for the picture. */
#define CITY_X  14
#define CITY_Z  18

/* Rows of windows, some of them dark, for the walls. */
static void use_windows(void)
{
    static GLuint tex = 0;
    static unsigned char m[64][64][4];
    unsigned int u = 12345;
    int x, y, v, lit[8][8];

    if (tex != 0) {
        glBindTexture(GL_TEXTURE_2D, tex);
        return;
    }
    for (y = 0; y < 8; y++)
        for (x = 0; x < 8; x++) {
            u = u * 1103515245u + 12345u;
            v = (int)(u >> 16) & 255;
            lit[y][x] = v < 70 ? 45 : 170 + v / 3;
        }
    for (y = 0; y < 64; y++)
        for (x = 0; x < 64; x++) {
            v = (x & 7) < 1 || (x & 7) > 6 || (y & 7) < 2 ? 16 : lit[y / 8][x / 8];
            m[y][x][0] = m[y][x][1] = m[y][x][2] = (unsigned char)v;
            m[y][x][3] = 255;
        }
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    gluBuild2DMipmaps(GL_TEXTURE_2D, GL_RGBA, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, m);
}

/* The walls again, to multiply what is there by twice the picture itself or
 * by twice the windows. Gives whether it was adding. */
static int second_walls(int how)
{
    int add = glIsEnabled(GL_BLEND);

    glEnable(GL_BLEND);
    glBlendFunc(GL_DST_COLOR, GL_SRC_COLOR);
    if (how == WINDOWS) use_windows();
    return add;
}

static void end_walls(int add)
{
    glBindTexture(GL_TEXTURE_2D, cur->tex);
    glBlendFunc(GL_ONE, GL_ONE);
    if (!add) glDisable(GL_BLEND);
}

/* A wall from x0, z0 to x1, z1, with the picture from s0 to s1 and up to t. */
static void wall(float x0, float z0, float x1, float z1, float h, float s0, float s1, float t, float light, int again, int how, int seed)
{
    float a, b;

    if (again && how == WINDOWS) {
        a = (seed & 7) / 8.0f;
        b = ((seed >> 3) & 7) / 8.0f;
        glTexCoord2f(a, b);                 glVertex3f(x0, 0.0f, z0);
        glTexCoord2f(a + 0.5f, b);          glVertex3f(x1, 0.0f, z1);
        glTexCoord2f(a + 0.5f, b + h);      glVertex3f(x1, h, z1);
        glTexCoord2f(a, b + h);             glVertex3f(x0, h, z0);
        return;
    }
    if (!again) glColor3f(light * V(P_RED), light * V(P_GREEN), light * V(P_BLUE));
    at_picture(s0, 0.0f);   glVertex3f(x0, 0.0f, z0);
    at_picture(s1, 0.0f);   glVertex3f(x1, 0.0f, z1);
    at_picture(s1, t);      glVertex3f(x1, h, z1);
    at_picture(s0, t);      glVertex3f(x0, h, z0);
}

/*
 * Down in the streets. They run half way between the towers, one to each unit;
 * the way goes four blocks on, three to the right, four on and three to the
 * left, for ever. */
#define BEND    0.4f            /* how early a corner is begun */
#define SEE     8               /* blocks */

static void way_at(float u, float *x, float *z)
{
    static int leg[4] = { 4, 3, 4, 3 }, dx[5] = { 0, 1, 0, -1, 0 }, dz[5] = { 1, 0, 1, 0, 1 };
    float bend = BEND * (float)PI / 2.0f, all = 14.0f - 8.0f * BEND + 4.0f * bend, n, s, t, a, b;
    int i;

    n = (float)floor(u / all);
    u -= n * all;
    *x = 0.5f;
    *z = 0.5f + 8.0f * n;
    for (i = 0; i < 3; i++) {
        s = leg[i] - 2.0f * BEND + bend;
        if (u < s) break;
        u -= s;
        *x += dx[i] * leg[i];
        *z += dz[i] * leg[i];
    }
    s = leg[i] - 2.0f * BEND;
    if (u < s) {
        a = BEND + u;
        b = 0.0f;
    } else {
        t = (u - s) / BEND;
        a = BEND + s + BEND * (float)sin(t);
        b = BEND * (1.0f - (float)cos(t));
    }
    *x += dx[i] * a + dx[i + 1] * b;
    *z += dz[i] * a + dz[i + 1] * b;
}

/* Which way to look at u, in radians: 0 is on, more is to the right. */
static float look_at(float u)
{
    float x0, z0, x1, z1;

    way_at(u - 0.25f, &x0, &z0);
    way_at(u + 0.75f, &x1, &z1);
    return (float)atan2(x1 - x0, z1 - z0);
}

/* With City pulse on, and while there are beats, the whole city is dimmer
 * between them and flares on each. */
static float city_pulse(void)
{
    return ON(P_PULSE) ? 1.0f + beating * (0.95f * beat - 0.45f) : 1.0f;
}

static void draw_streets(float angle, float light)
{
    float street = ON(P_PULSE) ? beat : 0.0f;
    static float high[32][32];
    static int held_x[32][32], held_z[32][32];
    static struct { float x, z, h, t, light, c[3]; int ix, iz, seed; } b[(2 * SEE + 1) * (2 * SEE + 1)], *q;
    float u = angle * 0.024f, x, z, way, fx, fz, rx, rz, d, side, to, h, e, w = 0.27f, across, tall = 0.6f + 4.0f * V(P_AMOUNT), eye, field = held_in(62.0f * lens() / (V(P_SIZE) < 0.6f ? 0.6f : V(P_SIZE)), 5.0f, 125.0f), red = V(P_RED), green = V(P_GREEN), blue = V(P_BLUE), s;
    int how = (int)SET(P_WALLS), sound, n = 0, i, k, m, ix, iz, pass, add = 0, more = 0;
    unsigned int v;

    light *= city_pulse();
    hear();
    sound = bands > 0 && now() - band_time < 1.0;
    way_at(u, &x, &z);
    way = look_at(u) + V(P_ROTY) * (float)PI / 180.0f;
    fx = (float)sin(way);
    fz = (float)cos(way);
    rx = fz;
    rz = -fx;
    eye = 0.42f + 0.10f * (float)sin(u * 0.7);
    across = (float)tan(field * PI / 360.0) * win_w / win_h;

    /* The towers that may be in sight. */
    for (iz = (int)floor(z) - SEE; iz <= (int)floor(z) + SEE; iz++)
        for (ix = (int)floor(x) - SEE; ix <= (int)floor(x) + SEE; ix++) {
            d = (ix - x) * fx + (iz - z) * fz;
            side = (float)fabs((ix - x) * rx + (iz - z) * rz);
            if (d < -0.4f || side > d * across + 0.9f || d * d + side * side > (float)SEE * SEE || n >= (int)(sizeof b / sizeof b[0])) continue;
            q = &b[n++];
            q->ix = ix;
            q->iz = iz;
            q->x = (float)ix;
            q->z = (float)iz;
            v = (unsigned int)iz * 73856093u ^ (unsigned int)ix * 19349663u;
            v = (v ^ (v >> 13)) * 1274126177u;
            q->seed = (int)(v >> 20);
            tiny_at(there_and_back((ix + 0.5f) / 4.0f), there_and_back((iz + 0.5f) / 4.0f), q->c);
            to = sound ? band_at(((v >> 8) & 255) / 255.0f) : 0.30f * q->c[0] + 0.59f * q->c[1] + 0.11f * q->c[2];
            to = 0.15f + (0.45f + 0.75f * ((v >> 16) & 255) / 255.0f) * (to * (0.35f + 0.65f * to));
            i = ix & 31;
            k = iz & 31;
            if (held_x[k][i] != ix || held_z[k][i] != iz) {
                held_x[k][i] = ix;
                held_z[k][i] = iz;
                high[k][i] = to;
            }
            if (!rough) high[k][i] += (to - high[k][i]) * (to > high[k][i] ? 0.35f : 0.12f);
            d = (float)sqrt(d * d + side * side) / SEE;
            e = ring_at(d);
            h = high[k][i] * (1.0f + 0.25f * beat) + 0.30f * e;
            if (q->seed & 1) q->seed += 10 * beats;     /* other windows */
            q->t = h > 1.0f ? 1.0f : 0.15f + 0.85f * h;
            q->h = 0.55f + h * tall;
            q->light = d < 1.0f ? light * (1.0f - d * d) * (1.0f + 1.6f * e) : 0.0f;
        }

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspective(field, (double)win_w / win_h, 0.05, 20.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glRotatef(14.0f * (look_at(u + 0.3f) - look_at(u - 0.3f)), 0.0f, 0.0f, 1.0f);   /* into the bend */
    glRotatef(-9.0f + held_in(V(P_ROTX), -50.0f, 40.0f), 1.0f, 0.0f, 0.0f);
    glRotatef(way * 180.0f / (float)PI, 0.0f, 1.0f, 0.0f);
    glScalef(1.0f, 1.0f, -1.0f);            /* on is into the screen */
    glTranslatef(-x, -eye, -z);

    for (pass = 0; pass < (how == PLAIN ? 1 : 2); pass++) {
        if (pass == 1) {
            add = second_walls(how);
            glColor3f(1.0f, 1.0f, 1.0f);
        }
        glBegin(GL_QUADS);
        for (q = b; q < b + n; q++) {
            e = (float)fabs(x - q->x) > w ? (x > q->x ? w : -w) : 0.0f;
            if (e != 0.0f) {
                s = (float)(q->iz - 4 * (int)floor(q->iz / 4.0f));
                m = (int)floor(q->iz / 4.0f) & 1;
                s = m ? 4.0f - s : s;
                to = m ? -1.0f : 1.0f;
                wall(q->x + e, q->z - w, q->x + e, q->z + w, q->h, (s + to * 0.03f) / 4.0f, (s + to * 0.97f) / 4.0f, q->t, 0.72f * q->light, pass, how, q->seed);
            }
            e = (float)fabs(z - q->z) > w ? (z > q->z ? w : -w) : 0.0f;
            if (e != 0.0f) {
                s = (float)(q->ix - 4 * (int)floor(q->ix / 4.0f));
                m = (int)floor(q->ix / 4.0f) & 1;
                s = m ? 4.0f - s : s;
                to = m ? -1.0f : 1.0f;
                wall(q->x - w, q->z + e, q->x + w, q->z + e, q->h, (s + to * 0.03f) / 4.0f, (s + to * 0.97f) / 4.0f, q->t, q->light, pass, how, q->seed >> 3);
            }
        }
        glEnd();
        if (pass == 1) end_walls(add);
    }
    glDisable(GL_TEXTURE_2D);
    if (!rough) {
        more = fine_lines();
        /* The edges that can be seen: up a corner, over the top, and down. */
        for (q = b; q < b + n; q++) {
            d = 1.1f * q->light;
            glColor3f(d * red * (0.15f + q->c[0]), d * green * (0.15f + q->c[1]), d * blue * (0.15f + q->c[2]));
            for (m = 0; m < 2; m++) {
                e = m ? z - q->z : x - q->x;
                if (fabs(e) <= w) continue;
                e = e > 0.0f ? w : -w;
                glBegin(GL_LINE_STRIP);
                for (k = 0; k < 4; k++) {
                    to = k < 2 ? -w : w;
                    glVertex3f(q->x + (m ? to : e), k == 1 || k == 2 ? q->h : 0.0f, q->z + (m ? e : to));
                }
                glEnd();
            }
        }
        /* The middle of the streets, in dashes, and the foot of the walls. */
        glBegin(GL_LINES);
        for (q = b; q < b + n; q++) {
            d = (0.8f + 1.2f * street) * q->light;
            glColor3f(0.10f * d * red, 0.50f * d * green, d * blue);
            for (k = 0; k < 2; k++) {
                to = -0.25f + 0.5f * k;
                glVertex3f(q->x + 0.5f, 0.0f, q->z + to - 0.1f);
                glVertex3f(q->x + 0.5f, 0.0f, q->z + to + 0.1f);
                glVertex3f(q->x + to - 0.1f, 0.0f, q->z + 0.5f);
                glVertex3f(q->x + to + 0.1f, 0.0f, q->z + 0.5f);
            }
            e = x > q->x ? w : -w;
            glVertex3f(q->x + e, 0.0f, q->z - w);
            glVertex3f(q->x + e, 0.0f, q->z + w);
            e = z > q->z ? w : -w;
            glVertex3f(q->x - w, 0.0f, q->z + e);
            glVertex3f(q->x + w, 0.0f, q->z + e);
        }
        glEnd();
        end_lines(more);
    }
    glEnable(GL_TEXTURE_2D);
}

static void draw_city(float angle, float light)
{
    float street = ON(P_PULSE) ? beat : 0.0f;
    static float high[CITY_Z][CITY_X];
    static int held[CITY_Z];
    float a = angle * (float)PI / 180.0f, size = V(P_SIZE), tall = 0.5f + 4.5f * V(P_AMOUNT), gone, turn = 0.0f, eye = 0.0f;
    float c[CITY_Z][CITY_X][3], z[CITY_Z], fog[CITY_Z], top[CITY_Z][CITY_X], lit[CITY_Z][CITY_X], x, x0, x1, z0, z1, h, d, to, grain, s, side, red = V(P_RED), green = V(P_GREEN), blue = V(P_BLUE);
    int view = (int)SET(P_VIEW), over = view == OVER, sound, first, i, k, m, r, at[CITY_Z], add, how = (int)SET(P_WALLS), pass;
    unsigned int u;

    if (ON(P_STREETS)) {
        draw_streets(angle, light);
        return;
    }

    light *= city_pulse();
    hear();
    sound = bands > 0 && now() - band_time < 1.0;
    gone = over ? angle * 0.045f : 0.0f;
    first = (int)floor(gone);
    for (k = 0; k < CITY_Z; k++) {
        r = first + k;
        m = at[k] = (r % CITY_Z + CITY_Z) % CITY_Z;
        if (held[m] != r) {             /* a new row, far off in the dark */
            held[m] = r;
            for (i = 0; i < CITY_X; i++) high[m][i] = 0.0f;
        }
        z[k] = over ? -(k + 0.5f - (gone - first)) : 0.5f * (CITY_Z - 1) - k;
        fog[k] = over ? -z[k] / (CITY_Z - 0.5f) : 0.55f * k / (CITY_Z - 1);
        fog[k] = fog[k] < 0.0f ? 1.0f : light * (1.0f - fog[k] * fog[k]);
        for (i = 0; i < CITY_X; i++) {
            tiny_at((i + 0.5f) / CITY_X, there_and_back((r + 0.5f) / CITY_Z), c[k][i]);
            u = (unsigned int)r * 73856093u ^ (unsigned int)i * 19349663u;
            u = (u ^ (u >> 13)) * 1274126177u;
            grain = 0.45f + 0.75f * ((u >> 16) & 255) / 255.0f;
            to = sound ? band_at(i / (CITY_X - 1.0f)) : 0.30f * c[k][i][0] + 0.59f * c[k][i][1] + 0.11f * c[k][i][2];
            to = 0.06f + grain * (to * (0.35f + 0.65f * to));
            if (!rough) high[m][i] += (to - high[m][i]) * (to > high[m][i] ? 0.35f : 0.12f);
            /* A beat lifts all of it, and its ring what it passes. */
            x = i - 0.5f * (CITY_X - 1);
            d = k - 0.5f * (CITY_Z - 1);
            d = ring_at(over ? k / (CITY_Z - 1.0f) : (float)sqrt(x * x + d * d) / (0.6f * CITY_Z));
            /* Flown over, the nearest must not stand in the way. */
            x = over && k < 6 ? k / 6.0f : 1.0f;
            top[k][i] = high[m][i] * (1.0f + 0.30f * x * beat) + 0.32f * x * d;
            lit[k][i] = fog[k] + light * 0.75f * d;
        }
    }
    if (over) {
        over_view();
        glRotatef(9.0f, 1.0f, 0.0f, 0.0f);
        glTranslatef(0.0f, -(0.9f + 0.28f * tall), 0.0f);
    } else {
        /* Only the walls towards the front are there. */
        turn = held_in(V(P_ROTY), -60.0f, 60.0f) + (view == STILL ? 0.0f : 32.0f * (float)sin(a * 0.3));
        turn = held_in(turn, -75.0f, 75.0f);
        plain_view();
        glTranslatef(0.0f, -0.20f, 0.0f);
        glScalef(0.165f * size, 0.165f * size, 0.165f * size);
        glRotatef(27.0f + held_in(V(P_ROTX), -25.0f, 60.0f), 1.0f, 0.0f, 0.0f);
        glRotatef(turn, 0.0f, 1.0f, 0.0f);
        eye = -16.0f * how_far() / 3.0f / (size < 0.3f ? 0.3f : size) * (float)sin(turn * PI / 180.0);
    }
    /* The walls that can be seen: the front, and the one towards the eye. */
    for (add = pass = 0; pass < (how == PLAIN ? 1 : 2); pass++) {
        if (pass == 1) {
            add = second_walls(how);
            glColor3f(1.0f, 1.0f, 1.0f);
        }
        glBegin(GL_QUADS);
        for (k = 0; k < CITY_Z; k++) {
            z0 = z[k] + 0.33f;
            z1 = z[k] - 0.33f;
            for (i = 0; i < CITY_X; i++) {
                x = i - 0.5f * (CITY_X - 1) + (i < CITY_X / 2 ? -0.35f : 0.35f);
                x0 = x - 0.33f;
                x1 = x + 0.33f;
                h = top[k][i];
                to = h > 1.0f ? 1.0f : h;
                h *= tall;
                s = (float)i / CITY_X;
                r = at[k] * 5 + i * 11 + ((i + at[k]) & 1 ? 5 * beats : 0);     /* other windows */
                wall(x0, z0, x1, z0, h, s, s + 1.0f / CITY_X, to, lit[k][i], pass, how, r);
                if (eye > x0 && eye < x1) continue;
                side = eye < x0 ? x0 : x1;
                wall(side, z0, side, z1, h, s, s + 1.0f / CITY_X, to, 0.38f * lit[k][i], pass, how, r >> 1);
            }
        }
        glEnd();
        if (pass == 1) end_walls(add);
    }
    glDisable(GL_TEXTURE_2D);
    /* The roofs, then the edges and the streets in light. */
    for (m = 0; m < (rough ? 1 : 2); m++) {
        if (m == 1) add = fine_lines();
        if (m == 0) glBegin(GL_QUADS);
        for (k = 0; k < CITY_Z; k++) {
            z0 = z[k] + 0.33f;
            z1 = z[k] - 0.33f;
            for (i = 0; i < CITY_X; i++) {
                x = i - 0.5f * (CITY_X - 1) + (i < CITY_X / 2 ? -0.35f : 0.35f);
                x0 = x - 0.33f;
                x1 = x + 0.33f;
                h = top[k][i] * tall;
                d = lit[k][i] * (m == 0 ? 0.55f : 1.1f);
                s = m == 0 ? 0.03f : 0.15f;
                glColor3f(d * red * (s + c[k][i][0]), d * green * (s + c[k][i][1]), d * blue * (s + c[k][i][2]));
                if (m == 1) glBegin(GL_LINE_LOOP);
                glVertex3f(x0, h, z0);
                glVertex3f(x1, h, z0);
                glVertex3f(x1, h, z1);
                glVertex3f(x0, h, z1);
                if (m == 1) glEnd();
            }
        }
        if (m == 0) glEnd();
    }
    if (!rough) {
        glBegin(GL_LINES);
        for (k = 0; k < CITY_Z; k++) {
            d = (0.45f + 0.9f * street) * fog[k];
            glColor3f(0.10f * d * red, 0.45f * d * green, d * blue);
            glVertex3f(-0.5f * CITY_X - 0.35f, 0.0f, z[k] - 0.5f);
            glVertex3f(0.5f * CITY_X + 0.35f, 0.0f, z[k] - 0.5f);
        }
        for (i = 0; i <= CITY_X + 1; i++) {
            x = i <= CITY_X / 2 ? i - 0.5f * CITY_X - 0.35f : i - 1 - 0.5f * CITY_X + 0.35f;
            d = (0.45f + 0.9f * street) * fog[0];
            glColor3f(0.10f * d * red, 0.45f * d * green, d * blue);
            glVertex3f(x, 0.0f, z[0] + 0.5f);
            d = (0.45f + 0.9f * street) * fog[CITY_Z - 1];
            glColor3f(0.10f * d * red, 0.45f * d * green, d * blue);
            glVertex3f(x, 0.0f, z[CITY_Z - 1] - 0.5f);
        }
        glEnd();
        end_lines(add);
    }
    glEnable(GL_TEXTURE_2D);
}

/*
 * Chrome titles. A letter is one or more lines on a grid 4 wide and 6 high,
 * each point two digits; a line that ends where it began is closed. An a, b
 * or c after a point makes its corner a curve that begins 1, 1.5 or 2 before
 * it. The lines are drawn wide, with a slope along their edges, and deep.
 */
static char *letter[64] = {
    "", "0206 0001", "0406 2426", "", "", "", "4004a06a36a34a02a00a30a42", "0406", "1605b01b10", "0615b11b00", "",
    "0343 2125", "1100", "0333", "0001", "0046", "0306c46c40c00c03", "051610", "0506b46b43b0040",
    "0506b46b43b13 1343b40b00b01", "30360242", "46060343b40b00b01", "4546b06c00b40b43b03", "064610",
    "2303b06b46b43b23 2303b00b40b43b23", "0100b40c46b06b03b43", "0102 0405", "", "", "", "", "0506b46b44b24b23 2021",
    "", "002640 1232", "030646b43b03 0343b40b0003", "4546c06c00c40c41", "000646c40c00", "46060040 0333",
    "460600 0333", "4546c06c00c40c4323", "0006 4046 0343", "0006", "4640c00c01", "0006 460340", "060040",
    "0006234640", "00064046", "0306c46c40c00c03", "000646b43b03", "0306c46c40c00c03 2240", "000646b43b03 2340",
    "4546b06b03b43b40b00b01", "0646 2620", "0600c40c46", "062046", "0610233046", "0046 0640", "062346 2320",
    "06460040", "", "", "", "", ""
};

#define STEPS   5               /* pieces in a curve, at most */
#define FRONT   0.30f           /* half as wide as the flat of a line */
#define WIDTH   0.56f           /* and with its slopes */

struct corner { float x, y, nx, ny, nz; int z; };       /* z: 0 front, 1 shoulder, 2 back */
struct glyph { int n, done; float wide; struct corner *c; };

static char title[TITLE + 1] = "O2FX";
static double title_time = 0.0;         /* when it began to fly in */

/* Take the first of `text` that there are letters for. */
static void set_title(const char *text)
{
    int n = 0, c;

    for (; *text && n < TITLE; text++) {
        c = (unsigned char)*text;
        if (c >= 'a' && c <= 'z') c += 'A' - 'a';
        if (c == '|' || c == '\n') c = '|';
        else if (c < 32 || c >= 96 || (c != ' ' && letter[c - 32][0] == 0)) continue;
        title[n++] = (char)c;
    }
    title[n] = 0;
    title_time = now();
    title_stale = 1;
}

static char *title_now(void)
{
    return title;
}

static void corner(struct glyph *g, float x, float y, int z, float nx, float ny, float nz)
{
    struct corner *c = &g->c[g->n++];

    c->x = x; c->y = y; c->z = z;
    c->nx = nx; c->ny = ny; c->nz = nz;
}

/* Between the edge a-b at the front and c-d further out: the slope, and the
 * wall behind it. The way out is na at one end and nb at the other. */
static void slope(struct glyph *g, float *a, float *b, float *c, float *d, float *na, float *nb)
{
    corner(g, a[0], a[1], 0, 0.7f * na[0], 0.7f * na[1], 0.71f);
    corner(g, b[0], b[1], 0, 0.7f * nb[0], 0.7f * nb[1], 0.71f);
    corner(g, d[0], d[1], 1, 0.7f * nb[0], 0.7f * nb[1], 0.71f);
    corner(g, c[0], c[1], 1, 0.7f * na[0], 0.7f * na[1], 0.71f);
    corner(g, c[0], c[1], 1, na[0], na[1], 0.0f);
    corner(g, d[0], d[1], 1, nb[0], nb[1], 0.0f);
    corner(g, d[0], d[1], 2, nb[0], nb[1], 0.0f);
    corner(g, c[0], c[1], 2, na[0], na[1], 0.0f);
}

/* Read a line of a letter into p, its curves in `steps` pieces each. Gives
 * the points; *text is left at the next line. */
#define POINTS  64

static int read_line(char **text, int steps, float p[POINTS][2])
{
    float c[16][3], in[2], out[2], a, b, len, t, u, w[4];
    char *s = *text;
    int corners, i, j, k, n = 0;

    for (corners = 0; s[0] >= '0' && s[1] >= '0' && corners < 16; corners++) {
        c[corners][0] = (float)(s[0] - '0');
        c[corners][1] = (float)(s[1] - '0');
        c[corners][2] = 0.0f;
        s += 2;
        if (*s >= 'a') c[corners][2] = 1.0f + 0.5f * (*s++ - 'a');
    }
    if (*s == ' ') s++;
    *text = s;
    for (i = 0; i < corners && n + steps + 1 < POINTS; i++) {
        if (c[i][2] == 0.0f || i == 0 || i == corners - 1) {
            p[n][0] = c[i][0];
            p[n++][1] = c[i][1];
            continue;
        }
        /* As far along each side as there is room for beside the next curve. */
        for (j = 0; j < 2; j++) {
            k = j == 0 ? i - 1 : i + 1;
            a = c[k][0] - c[i][0];
            b = c[k][1] - c[i][1];
            len = (float)sqrt(a * a + b * b);
            t = c[i][2] + c[k][2] > len ? len * c[i][2] / (c[i][2] + c[k][2]) : c[i][2];
            (j == 0 ? in : out)[0] = a * t / len;
            (j == 0 ? in : out)[1] = b * t / len;
        }
        for (j = 0; j <= steps; j++) {          /* very nearly part of a circle */
            t = (float)j / steps;
            u = 1.0f - t;
            w[0] = u * u * u;
            w[1] = 3.0f * u * u * t * 0.448f;
            w[2] = 3.0f * u * t * t * 0.448f;
            w[3] = t * t * t;
            for (k = 0; k < 2; k++) p[n][k] = c[i][k] + in[k] * (w[0] + w[1]) + out[k] * (w[2] + w[3]);
            /* Two curves may meet at a point. */
            if (n == 0 || fabs(p[n][0] - p[n - 1][0]) + fabs(p[n][1] - p[n - 1][1]) > 0.01) n++;
        }
    }
    /* Or a curve may end where the line does. */
    if (n > 2 && fabs(p[n - 1][0] - p[n - 2][0]) + fabs(p[n - 1][1] - p[n - 2][1]) < 0.01) n--;
    return n;
}

static struct glyph *glyph_of(int ch, int steps)
{
    static struct glyph all[STEPS + 1][64];
    struct glyph *g = &all[steps][(ch - 32) & 63];
    char *s = letter[(ch - 32) & 63];
    static float p[POINTS][2], n[POINTS][2], m[POINTS][2];
    float in[2][2][2], out[2][2][2], way[2][2][2], tip[2], len, dot, end = WIDTH - FRONT, dx, dy, w;
    int count, closed, i, j, k, q;

    if (g->done) return g;
    g->done = 1;
    g->wide = 2.0f;                     /* a space */
    if (*s == 0) return g;
    g->c = (struct corner *)malloc((strlen(s) / 2 * (STEPS + 1) * 20 + 80) * sizeof(struct corner));
    if (g->c == NULL) die("out of memory");
    g->wide = 0.0f;
    while (*s) {
        count = read_line(&s, steps, p);
        for (i = 0; i < count; i++)
            if (p[i][0] > g->wide) g->wide = p[i][0];
        closed = p[0][0] == p[count - 1][0] && p[0][1] == p[count - 1][1];
        for (i = 0; i < count - 1; i++) {       /* to the left of each piece */
            dx = p[i + 1][0] - p[i][0];
            dy = p[i + 1][1] - p[i][1];
            len = (float)sqrt(dx * dx + dy * dy);
            n[i][0] = -dy / len;
            n[i][1] = dx / len;
        }
        for (i = 0; i < count; i++) {           /* where two meet, between them */
            j = i > 0 ? i - 1 : closed ? count - 2 : 0;
            k = i < count - 1 ? i : closed ? 0 : count - 2;
            dot = 1.0f + n[j][0] * n[k][0] + n[j][1] * n[k][1];
            if (dot < 0.4f) dot = 0.4f;
            m[i][0] = (n[j][0] + n[k][0]) / dot;
            m[i][1] = (n[j][1] + n[k][1]) / dot;
        }
        for (i = 0; i < count - 1; i++) {
            dx = n[i][1];
            dy = -n[i][0];
            for (j = 0; j < 2; j++)             /* its two ends */
                for (k = 0; k < 2; k++) {       /* left and right */
                    w = k == 0 ? 1.0f : -1.0f;
                    /* Round a curve the light goes round too. */
                    q = i + j;
                    len = (float)sqrt(m[q][0] * m[q][0] + m[q][1] * m[q][1]);
                    dot = m[q][0] / len * n[i][0] + m[q][1] / len * n[i][1];
                    way[j][k][0] = w * (dot > 0.95f ? m[q][0] / len : n[i][0]);
                    way[j][k][1] = w * (dot > 0.95f ? m[q][1] / len : n[i][1]);
                    for (q = 0; q < 2; q++) {
                        in[j][k][q] = p[i + j][q] + w * FRONT * m[i + j][q];
                        out[j][k][q] = p[i + j][q] + w * WIDTH * m[i + j][q];
                    }
                    if (!closed && j == 0 && i == 0) {
                        out[j][k][0] -= end * dx;
                        out[j][k][1] -= end * dy;
                    }
                    if (!closed && j == 1 && i == count - 2) {
                        out[j][k][0] += end * dx;
                        out[j][k][1] += end * dy;
                    }
                }
            corner(g, in[0][0][0], in[0][0][1], 0, 0.0f, 0.0f, 1.0f);
            corner(g, in[0][1][0], in[0][1][1], 0, 0.0f, 0.0f, 1.0f);
            corner(g, in[1][1][0], in[1][1][1], 0, 0.0f, 0.0f, 1.0f);
            corner(g, in[1][0][0], in[1][0][1], 0, 0.0f, 0.0f, 1.0f);
            slope(g, in[0][0], in[1][0], out[0][0], out[1][0], way[0][0], way[1][0]);
            slope(g, in[0][1], in[1][1], out[0][1], out[1][1], way[0][1], way[1][1]);
            tip[0] = -dx;
            tip[1] = -dy;
            if (!closed && i == 0) slope(g, in[0][0], in[0][1], out[0][0], out[0][1], tip, tip);
            tip[0] = dx;
            tip[1] = dy;
            if (!closed && i == count - 2) slope(g, in[1][0], in[1][1], out[1][0], out[1][1], tip, tip);
        }
    }
    return g;
}

/* One letter of the word: where its middle is, and how it is turned. */
static void draw_letter(struct glyph *g, float x, float y, float half, float deep, float yaw, float light, float sweep, int pass)
{
    float cy = (float)cos(yaw), sy = (float)sin(yaw), nx, nz, px, py, d, z;
    struct corner *c;
    int i, k, any, shine = pass == 2;
    float s[4];

    for (i = 0; i < g->n; i += 4) {
        c = g->c + i;
        /* Of a slope its outer edge, of a wall the one at the back. */
        if (pass == 1 && c->nz > 0.9f) continue;
        if (pass == 1) c += 2;
        for (any = k = 0; k < (pass == 1 ? 2 : 4); k++, c++) {
            px = (x + c->x - 0.5f * g->wide) / half;
            py = (y + c->y - 3.0f) / half;
            nx = c->nx * cy + c->nz * sy;
            nz = c->nz * cy - c->nx * sy;
            if (shine) {                /* a glint that runs along, and the lamp */
                if (c->z == 2 || c->nz < 0.1f) break;
                d = 1.0f - 3.5f * (float)fabs(px + 0.5f * py - sweep);
                d = d > 0.0f ? 0.9f * d * d : 0.0f;
                z = -0.36f * nx + 0.60f * c->ny + 0.71f * nz;
                if (z > 0.9f) d += (z - 0.9f) * 6.0f;
                s[k] = d * light;
                if (s[k] > 0.01f) any = 1;
                continue;
            }
            d = light * (0.80f + 0.20f * c->ny + (c->nz > 0.9f ? 0.12f : 0.0f)) * (nz > 0.0f ? 1.0f : 0.5f);
            if (c->z == 2) d *= 0.35f;
            glColor3f(d * V(P_RED), d * V(P_GREEN), d * V(P_BLUE));
            at_picture(there_and_back(0.5f + 0.34f * px + 0.20f * nx), there_and_back(0.5f + 0.5f * py + 0.24f * c->ny));
            z = c->z == 0 ? deep : c->z == 1 ? deep - 0.30f : -deep;
            glVertex3f(c->x - 0.5f * g->wide, c->y - 3.0f, z);
        }
        if (!any) continue;
        for (c = g->c + i, k = 0; k < 4; k++, c++) {
            glColor3f(s[k], s[k], s[k]);
            glVertex3f(c->x - 0.5f * g->wide, c->y - 3.0f, c->z == 0 ? deep : deep - 0.30f);
        }
    }
}

static void draw_titles(float angle, float light)
{
    char line[TITLE + 1][TITLE + 1], *p, *space;
    float wide[TITLE + 1], widest = 1.0f, a = angle * (float)PI / 180.0f, size = V(P_SIZE), deep = 0.4f + 2.2f * V(P_AMOUNT), scale, x, y, t, e, turn, sweep, r[4];
    double since = now() - title_time;
    int lines = 0, n = 0, i, k, m, pass, count, steps, add = 0;
    unsigned int u;
    struct glyph *g;

    n = (int)strlen(title);
    steps = n <= 10 ? STEPS : n <= 20 ? 4 : 3;
    n = 0;
    /* In lines of about a dozen, or where there is a bar. */
    for (p = title; *p || n > 0; ) {
        if (*p == 0 || *p == '|' || (*p == ' ' && n >= 1)) {
            space = strpbrk(*p ? p + 1 : p, " |");
            k = space ? (int)(space - p) - 1 : *p ? (int)strlen(p + 1) : 0;
            if (*p != ' ' || n + 1 + k > 12) {
                line[lines++][n] = 0;
                n = 0;
                if (*p) p++;
                continue;
            }
        }
        if (*p != ' ' || n > 0) line[lines][n++] = *p;
        p++;
    }
    if (lines == 0) return;
    for (i = 0; i < lines; i++) {
        for (wide[i] = -2.1f, p = line[i]; *p; p++) wide[i] += glyph_of(*p, steps)->wide + 2.1f;
        if (wide[i] > widest) widest = wide[i];
    }
    t = (float)win_w / win_h * 1.02f;
    scale = 2.0f * t / (widest + 1.2f);
    if (scale > 2.0f / (8.2f * lines)) scale = 2.0f / (8.2f * lines);
    if (scale > 0.17f) scale = 0.17f;
    scale *= size;
    turn = 26.0f * (float)sin(a * 0.8);
    sweep = 3.4f * (float)fmod(now() * 0.28, 1.0) - 1.7f;
    deep_view();
    glRotatef(5.0f * (float)sin(a * 0.53), 1.0f, 0.0f, 0.0f);
    glRotatef(turn, 0.0f, 1.0f, 0.0f);
    glScalef(scale, scale, scale);
    /* The letters, their edges once more as smooth lines, and the shine. */
    for (pass = 0; pass < (rough ? 1 : 3); pass++) {
        if (pass == 1) {
            add = fine_lines();
            glEnable(GL_TEXTURE_2D);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glDepthRange(0.0, 0.99998);     /* not those inside where two cross */
        }
        if (pass == 2) {
            end_lines(add);
            glDisable(GL_TEXTURE_2D);
            glEnable(GL_BLEND);
            glBlendFunc(GL_ONE, GL_ONE);
        }
        for (count = i = 0; i < lines; i++) {
            x = -0.5f * wide[i];
            y = 8.2f * (0.5f * (lines - 1) - i);
            for (p = line[i]; *p; p++, count++) {
                g = glyph_of(*p, steps);
                e = 1.0f - ((float)since - 0.08f * count) / 0.9f;
                e = e < 0.0f ? 0.0f : e;
                if (g->n > 0 && e < 1.0f) {
                    /* Each blows its own way on a beat. */
                    u = (unsigned int)(count + 1) * 2654435761u;
                    for (m = 0; m < 4; m++) r[m] = ((u >> (m * 8)) & 255) / 127.5f - 1.0f;
                    e = e * e * e;
                    t = beat * beat;
                    glPushMatrix();
                    glTranslatef(x + 0.5f * g->wide + 7.0f * t * r[0], y + 6.0f * t * r[1], 5.0f * t * (r[2] + 0.6f) - 60.0f * e);
                    t = 9.0f * e + 2.2f * t * r[3];
                    glRotatef(t * 180.0f / (float)PI, 0.0f, 1.0f, 0.0f);
                    glBegin(pass == 1 ? GL_LINES : GL_QUADS);
                    draw_letter(g, x + 0.5f * g->wide, y, 0.5f * widest, deep * 0.5f, t + turn * (float)PI / 180.0f,
                                light * (1.0f - e), sweep, pass);
                    glEnd();
                    glPopMatrix();
                }
                x += g->wide + 2.1f;
            }
        }
    }
    glDisable(GL_BLEND);
    glEnable(GL_TEXTURE_2D);
}

/*
 * Morph: the metal again, on its way from one solid to another. They are all
 * made once, with a point of each for every point of the others.
 */
#define SOLIDS  4               /* ball, ring, cube, star */

static float solid[SOLIDS][ALONG + 1][AROUND + 1][3];
static float melt_from[ALONG + 1][AROUND + 1][3], melt_now[ALONG + 1][AROUND + 1][3];
static float melt_at = 1.0f, melt_rest = 0.0f;
static int melt_to = 0;

static void make_solids(void)
{
    static float way[12][3];
    float x, y, z, r, g = 0.5257f, h = 0.8507f, t;
    double u, v;
    int i, j, k;

    for (i = 0; i < 4; i++) {           /* the corners of an icosahedron */
        x = i & 1 ? g : -g;
        y = i & 2 ? h : -h;
        way[i][0] = x;     way[i][1] = y;     way[i][2] = 0.0f;
        way[i + 4][0] = 0.0f; way[i + 4][1] = x; way[i + 4][2] = y;
        way[i + 8][0] = y; way[i + 8][1] = 0.0f; way[i + 8][2] = x;
    }
    for (j = 0; j <= ALONG; j++)
        for (i = 0; i <= AROUND; i++) {
            u = 2.0 * PI * (i % AROUND) / AROUND;
            v = PI * j / ALONG;
            x = (float)(sin(v) * cos(u));
            y = (float)cos(v);
            z = (float)(sin(v) * sin(u));
            if (j == 0 || j == ALONG) x = z = 0.0f;
            solid[0][j][i][0] = 0.95f * x;
            solid[0][j][i][1] = 0.95f * y;
            solid[0][j][i][2] = 0.95f * z;
            t = 0.80f - 0.34f * (float)cos(2.0 * v);    /* from the hole, over the top */
            solid[1][j][i][0] = t * (float)cos(u);
            solid[1][j][i][1] = 0.34f * (float)sin(2.0 * v);
            solid[1][j][i][2] = t * (float)sin(u);
            r = 0.82f / (float)pow(pow(fabs(x), 9.0) + pow(fabs(y), 9.0) + pow(fabs(z), 9.0), 1.0 / 9.0);
            solid[2][j][i][0] = r * x;
            solid[2][j][i][1] = r * y;
            solid[2][j][i][2] = r * z;
            for (r = 0.0f, k = 0; k < 12; k++) {
                t = x * way[k][0] + y * way[k][1] + z * way[k][2];
                if (t > r) r = t;
            }
            r = 0.50f + 0.85f * (float)pow(r, 9.0);
            solid[3][j][i][0] = r * x;
            solid[3][j][i][1] = r * y;
            solid[3][j][i][2] = r * z;
        }
    memcpy(melt_now, solid[0], sizeof melt_now);
    memcpy(melt_from, solid[0], sizeof melt_from);
}

/* On to the next, from whatever it is now. */
static void next_solid(void)
{
    if (melt_at < 0.5f) return;
    memcpy(melt_from, melt_now, sizeof melt_from);
    melt_to = (melt_to + 1) % SOLIDS;
    melt_at = 0.0f;
    melt_rest = 0.0f;
}

/* A sixtieth of a second. With no beats it goes on by itself. */
static void move_morph(void)
{
    if (melt_at < 1.0f) {
        melt_at += 1.0f / 50.0f;
        if (melt_at > 1.0f) melt_at = 1.0f;
    } else if ((melt_rest += 1.0f / 60.0f) > 3.0f) {
        next_solid();
    }
}

static void shape_morph(float angle)
{
    static int made = 0;
    float a = angle * (float)PI / 180.0f, e, w, run, x, y, z, t;
    float vy = V(P_ROTY) * (float)PI / 180.0f, vx = V(P_ROTX) * (float)PI / 180.0f;
    float ay = (float)cos(vy), by = (float)sin(vy), ax = (float)cos(vx), bx = (float)sin(vx);
    float cy = (float)cos(a * 0.7f), sy = (float)sin(a * 0.7f), cx = (float)cos(0.6f + a * 0.31f), sx = (float)sin(0.6f + a * 0.31f);
    int i, j, k;

    if (!made) make_solids();
    made = 1;
    e = melt_at * melt_at * (3.0f - 2.0f * melt_at);
    /* It runs most while it is on its way. */
    run = V(P_AMOUNT) * (0.10f + 0.9f * e * (1.0f - e) + 0.25f * beat);
    for (j = 0; j <= ALONG; j++)
        for (i = 0; i <= AROUND; i++) {
            for (k = 0; k < 3; k++) melt_now[j][i][k] = melt_from[j][i][k] + (solid[melt_to][j][i][k] - melt_from[j][i][k]) * e;
            x = melt_now[j][i][0];
            y = melt_now[j][i][1];
            z = melt_now[j][i][2];
            w = 1.0f + run * (float)(sin(x * 3.1 + a * 2.0) + sin(y * 3.7 - a * 1.6) + sin(z * 2.9 + a * 1.3)) / 3.0f;
            x *= w;
            y *= w;
            z *= w;
            t = x * cy + z * sy;
            z = z * cy - x * sy;
            x = t;
            t = y * cx - z * sx;
            z = y * sx + z * cx;
            y = t;
            /* Then as it is looked at: what it reflects stays where it is. */
            t = x * ay + z * by;
            z = z * ay - x * by;
            metal[j][i].p[0] = t;
            metal[j][i].p[1] = y * ax - z * bx;
            metal[j][i].p[2] = y * bx + z * ax;
        }
    light_metal(0, 0);
}

/* --------------------------------------------------- shatter, wormhole */

/*
 * Shatter: a beat breaks the picture like glass, round a point, and the
 * pieces fly out and come back. They all go by one number, how far out they
 * are; each has a way and a turn of its own.
 */
#define SPOKES  15
#define BREAKS  7

struct shard { int n; float p[10][2], c[2], go[3], axis[3], spin; };

static struct shard shard[SPOKES * BREAKS];
static int shards = 0;
static float glass_out = 0.0f, glass_go = 0.0f, glass_rest = 0.0f;

/* What of the piece is inside: x or y no more than 1 on the side of `sign`. */
static void cut_shard(struct shard *q, int axis, float sign)
{
    float was[10][2], a, b, t;
    int i, j, k, n = q->n;

    memcpy(was, q->p, sizeof was);
    q->n = 0;
    for (i = 0; i < n; i++) {
        j = (i + 1) % n;
        a = 1.0f - sign * was[i][axis];
        b = 1.0f - sign * was[j][axis];
        if (a >= 0.0f && q->n < 10) {
            q->p[q->n][0] = was[i][0];
            q->p[q->n++][1] = was[i][1];
        }
        if ((a >= 0.0f) != (b >= 0.0f) && q->n < 10) {
            t = a / (a - b);
            for (k = 0; k < 2; k++) q->p[q->n][k] = was[i][k] + (was[j][k] - was[i][k]) * t;
            q->n++;
        }
    }
}

static void break_glass(void)
{
    static float ring[BREAKS + 1] = { 0.0f, 0.13f, 0.32f, 0.58f, 0.92f, 1.35f, 1.95f, 5.0f };
    float way[SPOKES], far[BREAKS + 1][SPOKES], at[2], x, y, len;
    struct shard *q;
    int i, j, k, m;

    at[0] = 0.55f * some();
    at[1] = 0.45f * some();
    for (i = 0; i < SPOKES; i++) {
        way[i] = 2.0f * (float)PI * (i + 0.33f * some()) / SPOKES;
        for (j = 0; j <= BREAKS; j++) far[j][i] = ring[j] * (j == BREAKS ? 1.0f : 1.0f + 0.17f * some());
    }
    for (shards = j = 0; j < BREAKS; j++)
        for (i = 0; i < SPOKES; i++) {
            q = &shard[shards];
            q->n = 0;
            for (k = 0; k < 4; k++) {           /* across is as far as 16:9 makes it */
                if (j == 0 && k == 3) break;
                m = k == 1 || k == 2 ? (i + 1) % SPOKES : i;
                len = far[k < 2 ? j + 1 : j][m];
                q->p[k][0] = at[0] + len * (float)cos(way[m]) / WIDE;
                q->p[k][1] = at[1] + len * (float)sin(way[m]);
                q->n++;
            }
            for (k = 0; k < 4 && q->n >= 3; k++) cut_shard(q, k & 1, k < 2 ? 1.0f : -1.0f);
            if (q->n < 3) continue;
            for (x = y = 0.0f, k = 0; k < q->n; k++) {
                x += q->p[k][0] / q->n;
                y += q->p[k][1] / q->n;
            }
            q->c[0] = x;
            q->c[1] = y;
            x = (x - at[0]) * WIDE;
            y -= at[1];
            len = (float)sqrt(x * x + y * y) + 0.25f;
            q->go[0] = 1.1f * x / len + 0.35f * some();
            q->go[1] = 0.9f * y / len + 0.35f * some();
            q->go[2] = 0.35f + 0.75f * (some() + 1.0f) / (0.6f + len);
            for (len = 0.01f, k = 0; k < 3; k++) {
                q->axis[k] = some();
                len += q->axis[k] * q->axis[k];
            }
            q->axis[0] += 0.1f;
            len = (float)sqrt(q->axis[0] * q->axis[0] + q->axis[1] * q->axis[1] + q->axis[2] * q->axis[2]) + 1e-6f;
            for (k = 0; k < 3; k++) q->axis[k] /= len;
            q->spin = 2.6f * some() + 1.2f;
            shards++;
        }
}

static void hit_glass(float strength)
{
    if (glass_out <= 0.0f) break_glass();
    if (glass_go < 0.075f * strength) glass_go = 0.075f * strength;
    glass_rest = 0.0f;
}

/* A sixtieth of a second: out fast, back slowly. Left alone it breaks now
 * and then. */
static void move_glass(void)
{
    if (glass_out > 0.0f || glass_go > 0.0f) {
        glass_go -= 0.0030f * glass_out + 0.0007f;
        if (glass_go < 0.0f) glass_go *= 0.91f;
        glass_out += glass_go;
        if (glass_out > 1.8f) glass_out = 1.8f;
        if (glass_out <= 0.0f) glass_out = glass_go = 0.0f;
    } else if ((glass_rest += 1.0f / 60.0f) > 4.0f) {
        hit_glass(0.9f);
    }
}

static void draw_glass(float light, float wide)
{
    static float seen[SPOKES * BREAKS][10][3], face[SPOKES * BREAKS][3];
    float out = glass_out, far = 0.25f + 0.95f * V(P_AMOUNT), w, h = 1.2426f * V(P_SIZE), c, s, x, y, u, e, d, n[3], a[3], b[3];
    float red = V(P_RED), green = V(P_GREEN), blue = V(P_BLUE);
    struct shard *q;
    int i, j, k, add;

    w = h * (CUT && wide > WIDE ? WIDE : wide);
    if (CUT && wide < WIDE) h = w / WIDE;
    deep_view();
    glColor3f(light * red, light * green, light * blue);
    if (out <= 0.0f || shards == 0) {
        picture_quad(w, h);
        return;
    }
    for (i = 0, q = shard; i < shards; i++, q++) {
        c = (float)cos(q->spin * out * far);
        s = (float)sin(q->spin * out * far);
        a[0] = q->axis[0];
        a[1] = q->axis[1];
        a[2] = q->axis[2];
        for (j = 0; j < q->n; j++) {            /* turned about its middle */
            x = (q->p[j][0] - q->c[0]) * w;
            y = (q->p[j][1] - q->c[1]) * h;
            u = (a[0] * x + a[1] * y) * (1.0f - c);
            seen[i][j][0] = x * c - a[2] * y * s + a[0] * u + q->c[0] * w + q->go[0] * out * far;
            seen[i][j][1] = y * c + a[2] * x * s + a[1] * u + q->c[1] * h + (q->go[1] - 0.25f * out) * out * far;
            seen[i][j][2] = (a[0] * y - a[1] * x) * s + a[2] * u + q->go[2] * out * far;
        }
        face[i][0] = a[1] * s + a[0] * a[2] * (1.0f - c);
        face[i][1] = -a[0] * s + a[1] * a[2] * (1.0f - c);
        face[i][2] = c + a[2] * a[2] * (1.0f - c);
    }
    glBegin(GL_TRIANGLES);
    for (i = 0, q = shard; i < shards; i++, q++) {
        d = light * (0.50f + 0.50f * (float)fabs(face[i][2]));
        glColor3f(d * red, d * green, d * blue);
        for (j = 1; j < q->n - 1; j++)
            for (k = 0; k < 3; k++) {
                add = k == 0 ? 0 : j + k - 1;
                at_picture(0.5f + 0.5f * q->p[add][0], 0.5f + 0.5f * q->p[add][1]);
                glVertex3fv(seen[i][add]);
            }
    }
    glEnd();
    glDisable(GL_TEXTURE_2D);
    /* How thick the glass is, behind the picture. */
    e = 0.045f * V(P_SIZE);
    glBegin(GL_QUADS);
    for (i = 0, q = shard; i < shards; i++, q++) {
        for (k = 0; k < 3; k++) n[k] = face[i][k] * -e;
        for (j = 0; j < q->n; j++) {
            k = (j + 1) % q->n;
            a[0] = seen[i][j][0]; a[1] = seen[i][j][1]; a[2] = seen[i][j][2];
            b[0] = seen[i][k][0]; b[1] = seen[i][k][1]; b[2] = seen[i][k][2];
            d = light * (0.25f + 0.75f * (float)fabs(a[0] - b[0]) / ((float)fabs(a[0] - b[0]) + (float)fabs(a[1] - b[1]) + 0.001f));
            glColor3f(0.45f * d * red, 0.85f * d * green, 0.80f * d * blue);
            glVertex3fv(a);
            glVertex3fv(b);
            glColor3f(0.10f * d * red, 0.30f * d * green, 0.32f * d * blue);
            glVertex3f(b[0] + n[0], b[1] + n[1], b[2] + n[2]);
            glVertex3f(a[0] + n[0], a[1] + n[1], a[2] + n[2]);
        }
    }
    glEnd();
    if (!rough) {                               /* its edges */
        add = fine_lines();
        d = light * (out < 0.1f ? 10.0f * out : 1.0f);
        glColor4f(0.80f * light, 0.95f * light, light, 0.65f * d);
        for (i = 0, q = shard; i < shards; i++, q++) {
            glBegin(GL_LINE_LOOP);
            for (j = 0; j < q->n; j++) glVertex3fv(seen[i][j]);
            glEnd();
        }
        end_lines(add);
    }
    /* And a flash from those that are turned to the lamp. */
    add = glIsEnabled(GL_BLEND);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glBegin(GL_TRIANGLES);
    for (i = 0, q = shard; i < shards; i++, q++) {
        d = (float)fabs(-0.40f * face[i][0] + 0.52f * face[i][1] + 0.755f * face[i][2]);
        d = (d - 0.90f) * 9.0f * light * (out < 0.25f ? 4.0f * out : 1.0f);
        if (d < 0.02f) continue;
        glColor3f(d, d, d);
        for (j = 1; j < q->n - 1; j++) {
            glVertex3fv(seen[i][0]);
            glVertex3fv(seen[i][j]);
            glVertex3fv(seen[i][j + 1]);
        }
    }
    glEnd();
    if (!add) glDisable(GL_BLEND);
    glEnable(GL_TEXTURE_2D);
}

/*
 * Wormhole: a ride through a tube that bends, with the picture round the
 * inside. The low notes run down it towards the eye. The amount is how much
 * it bends.
 */
#define HOLE    26              /* rings that are seen */
#define ROUND   28              /* sides */
#define PIECE   0.4f            /* from ring to ring */
#define NOTES   48

static float hole_note[NOTES];

static void move_hole(void)
{
    float low = 0.0f;
    int i;

    if (bands > 3 && now() - band_time < 1.0) low = 0.25f * (band[0] + band[1] + band[2] + band[3]);
    low *= low;
    for (i = NOTES - 1; i > 0; i--) hole_note[i] = hole_note[i - 1];
    if (beat > low) low = beat;
    hole_note[0] += (low - hole_note[0]) * (low > hole_note[0] ? 0.30f : 0.15f);     /* no steps in the wall */
}

/* Turn a towards b by r. */
static void lean(float *a, float *b, float r)
{
    float c = (float)cos(r), s = (float)sin(r), t;
    int k;

    for (k = 0; k < 3; k++) {
        t = a[k] * c + b[k] * s;
        b[k] = b[k] * c - a[k] * s;
        a[k] = t;
    }
}

static float bend_at(float u)
{
    return (float)(0.62 * sin(u * 0.31) + 0.48 * sin(u * 0.74 + 1.0));
}

static void draw_hole(float angle, float light)
{
    static float ring[HOLE][ROUND + 1][3];
    float on[3], right[3], up[3], at[3], mid[HOLE][3], lit[HOLE], u = angle * 0.05f, part, step, w, p, d, a, side, wide = V(P_AMOUNT) * 1.3f, r;
    int first = (int)floor(u / PIECE), i, j, k, m, n;

    hear();
    part = u / PIECE - first;
    for (k = 0; k < 3; k++) on[k] = right[k] = up[k] = at[k] = 0.0f;
    on[2] = -1.0f;
    right[0] = up[1] = 1.0f;
    for (j = 0; j < HOLE; j++) {
        w = (first + j) * PIECE;
        step = j == 0 ? -part : j == 1 ? 1.0f - part : 1.0f;
        if (j == 1) at[0] = at[1] = at[2] = 0.0f;       /* from the eye, not the ring behind it */
        if (j > 0) {
            lean(on, right, wide * PIECE * step * bend_at(w));
            lean(on, up, wide * PIECE * step * 0.8f * bend_at(w * 0.83f + 40.0f));
        }
        for (k = 0; k < 3; k++) mid[j][k] = at[k] += on[k] * PIECE * step;
        d = (j - part) / (HOLE - 1.0f);
        d = d < 0.0f ? 0.0f : d;
        p = (1.0f - d) * (NOTES - 2);           /* what was heard then */
        n = (int)p;
        p = hole_note[n] + (hole_note[n + 1] - hole_note[n]) * (p - n);
        lit[j] = light * (1.0f - d * d) * (0.72f + 0.55f * p + 1.3f * ring_at(d));
        r = 1.0f - 0.34f * p;
        for (i = 0; i <= ROUND; i++) {
            a = 2.0f * (float)PI * (i % ROUND) / ROUND + (float)fmod(w * 0.16, 2.0 * PI);
            for (k = 0; k < 3; k++) ring[j][i][k] = at[k] + r * ((float)cos(a) * right[k] + (float)sin(a) * up[k]);
        }
    }
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    d = held_in(78.0f * lens() / (V(P_SIZE) < 0.6f ? 0.6f : V(P_SIZE)), 5.0f, 125.0f);
    gluPerspective(d, (double)win_w / win_h, 0.05, 20.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    for (k = 0; k < 3; k++) at[k] = mid[4][k] + (mid[5][k] - mid[4][k]) * part;
    a = 0.55f * wide * bend_at(u + 0.8f);       /* into the bend */
    /* As far to the side as the tunnel is there. */
    side = 70.0f - (float)(atan(tan(d * PI / 360.0) * win_w / win_h) * 180.0 / PI);
    side = held_in(side, 4.0f, 35.0f);
    glRotatef(held_in(V(P_ROTX), -side, side), 1.0f, 0.0f, 0.0f);
    glRotatef(held_in(V(P_ROTY), -side, side), 0.0f, 1.0f, 0.0f);
    gluLookAt(0.0, 0.0, 0.0, at[0], at[1], at[2], sin(a), cos(a), 0.0);
    /* From the far end, so that what is near lies over it. */
    for (j = HOLE - 2; j >= 0; j--) {
        glBegin(GL_TRIANGLE_STRIP);
        for (i = 0; i <= ROUND; i++)
            for (k = 1; k >= 0; k--) {
                d = lit[j + k];
                glColor3f(d * V(P_RED), d * V(P_GREEN), d * V(P_BLUE));
                m = ((first + j + k) % 8 + 8) % 8;
                at_picture(there_and_back(2.0f * i / ROUND), m <= 4 ? m / 4.0f : 2.0f - m / 4.0f);
                glVertex3fv(ring[j + k][i]);
            }
        glEnd();
    }
}

/* --------------------------------------------------- ink, mirror ball */

/* A small round light, to be added. */
static void use_spot(void)
{
    static GLuint tex = 0;
    static unsigned char m[32][32][4];
    float d;
    int x, y, v;

    if (tex != 0) {
        glBindTexture(GL_TEXTURE_2D, tex);
        return;
    }
    for (y = 0; y < 32; y++)
        for (x = 0; x < 32; x++) {
            d = ((x - 15.5f) * (x - 15.5f) + (y - 15.5f) * (y - 15.5f)) / (15.0f * 15.0f);
            v = d >= 1.0f ? 0 : (int)(255.0f * (1.0f - d) * (1.0f - d));
            m[y][x][0] = m[y][x][1] = m[y][x][2] = (unsigned char)v;
            m[y][x][3] = 255;
        }
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, m);
}

/* How far the whole picture reaches in flat_view, as Full has it. */
static void full_reach(float wide, float *w, float *h)
{
    *w = *h = 1.0f;
    if (!CUT) return;
    if (wide < WIDE) *h = wide / WIDE;
    else *w = WIDE / wide;
}

/*
 * Ink: what moves in the picture stirs a liquid and leaves glowing colour in
 * it. The liquid is a grid as fine as the small picture. Where the brightness
 * has changed, how it slopes there tells which way things went; that pushes.
 * The amount is how long the colour lasts.
 */
struct ink { float u, v, c[3]; };

static struct ink ink[TINY_H + 2][TINY_W + 2];

static void ink_drop(float s, float t, float far, float push, float *c)
{
    float dx, dy, g;
    int i, j, k;

    for (j = 1; j <= TINY_H; j++)
        for (i = 1; i <= TINY_W; i++) {
            dx = (i - 0.5f) / TINY_W - s;
            dy = ((j - 0.5f) / TINY_H - t) * 0.6f;
            g = (dx * dx + dy * dy) / (far * far);
            if (g > 4.0f) continue;
            g = (float)exp(-g);
            ink[j][i].u += push * g * dx / far;
            ink[j][i].v += push * g * dy / far;
            for (k = 0; k < 3; k++) ink[j][i].c[k] += g * c[k];
        }
}

/* A colour from round the wheel. */
static void ink_wheel(float at, float *c)
{
    int k;

    for (k = 0; k < 3; k++) {
        c[k] = 0.5f + 0.5f * (float)cos(2.0 * PI * (at - k / 3.0));
        c[k] *= c[k];                   /* purer */
    }
}

static void ink_burst(float strength)
{
    float c[3];
    int k;

    ink_wheel((float)drand48(), c);
    for (k = 0; k < 3; k++) c[k] *= 1.1f * strength;
    ink_drop(0.5f + 0.32f * some(), 0.5f + 0.32f * some(), 0.11f, 1.8f * strength, c);
}

static void ink_poke(float x, float y, float strength)
{
    float c[3];
    int k;

    ink_wheel(3.0f * hue + x, c);
    for (k = 0; k < 3; k++) c[k] *= 0.5f * strength;
    ink_drop(x, y, 0.05f, 0.8f * strength, c);
}

/* One picture's worth of it. */
static void stir_ink(void)
{
    static struct ink was[TINY_H + 2][TINY_W + 2];
    static float bright[NODES + 1][2][TINY_H][TINY_W], p[TINY_H + 2][TINY_W + 2], d[TINY_H + 2][TINY_W + 2];
    static int now_ins[NODES + 1], begun[NODES + 1];     /* for each `tiny` */
    float (*b)[TINY_W], (*o)[TINY_W], x, y, m, gx, gy, w, stay = 0.90f + 0.085f * V(P_AMOUNT), tone[TINY_W][3], top, a00, a01, a10, a11;
    struct ink *q, *e, *f;
    int i, j, k, n;

    o = bright[tiny_from][now_ins[tiny_from]];
    now_ins[tiny_from] = !now_ins[tiny_from];
    b = bright[tiny_from][now_ins[tiny_from]];
    for (j = 0; j < TINY_H; j++)
        for (i = 0; i < TINY_W; i++) b[j][i] = (0.30f * tiny[j][i][0] + 0.59f * tiny[j][i][1] + 0.11f * tiny[j][i][2]) / 255.0f;
    for (i = 0; i < TINY_W; i++) ink_wheel(5.0f * hue + 0.45f * i / TINY_W, tone[i]);
    for (j = 1; begun[tiny_from] && j < TINY_H - 1; j++)
        for (i = 1; i < TINY_W - 1; i++) {
            m = b[j][i] - o[j][i];
            w = (m < 0.0f ? -m : m) - 0.035f;
            if (w <= 0.0f) continue;            /* only noise */
            gx = 0.5f * (b[j][i + 1] - b[j][i - 1]);
            gy = 0.5f * (b[j + 1][i] - b[j - 1][i]);
            m = -m / (gx * gx + gy * gy + 0.004f);
            gx *= m;
            gy *= m;
            gx = gx > 3.0f ? 3.0f : gx < -3.0f ? -3.0f : gx;
            gy = gy > 3.0f ? 3.0f : gy < -3.0f ? -3.0f : gy;
            q = &ink[j + 1][i + 1];
            q->u += 0.50f * gx;
            q->v += 0.50f * gy;
            top = 1.0f;
            for (k = 0; k < 3; k++) if (tiny[j][i][k] > top) top = tiny[j][i][k];
            w = w > 0.25f ? 0.40f : 1.6f * w;
            for (k = 0; k < 3; k++) {           /* the one of the moment, and its own */
                m = tiny[j][i][k] / top;
                q->c[k] += w * (0.85f * tone[i][k] + 0.30f * m * m * m);
            }
        }
    begun[tiny_from] = 1;

    /* Where it turns, it turns a little more: a coarse grid would lose that. */
    for (j = 1; j <= TINY_H; j++)
        for (i = 1; i <= TINY_W; i++) d[j][i] = 0.5f * (ink[j][i + 1].v - ink[j][i - 1].v - ink[j + 1][i].u + ink[j - 1][i].u);
    for (j = 2; j < TINY_H; j++)
        for (i = 2; i < TINY_W; i++) {
            gx = (float)(fabs(d[j][i + 1]) - fabs(d[j][i - 1]));
            gy = (float)(fabs(d[j + 1][i]) - fabs(d[j - 1][i]));
            m = (gx < 0.0f ? -gx : gx) + (gy < 0.0f ? -gy : gy);
            if (m < 0.002f) continue;
            m = 0.45f * d[j][i] / m;
            ink[j][i].u += gy * m;
            ink[j][i].v -= gx * m;
        }

    /* What flows in must flow out: that is what makes it curl. */
    for (j = 1; j <= TINY_H; j++)
        for (i = 1; i <= TINY_W; i++) {
            d[j][i] = 0.5f * (ink[j][i + 1].u - ink[j][i - 1].u + ink[j + 1][i].v - ink[j - 1][i].v);
            p[j][i] *= 0.8f;
        }
    for (n = 0; n < 5; n++)
        for (j = 1; j <= TINY_H; j++)
            for (i = 1; i <= TINY_W; i++) p[j][i] = 0.25f * (p[j][i - 1] + p[j][i + 1] + p[j - 1][i] + p[j + 1][i] - d[j][i]);
    for (j = 1; j <= TINY_H; j++)
        for (i = 1; i <= TINY_W; i++) {
            ink[j][i].u -= 0.5f * (p[j][i + 1] - p[j][i - 1]);
            ink[j][i].v -= 0.5f * (p[j + 1][i] - p[j - 1][i]);
        }

    /* All of it goes where it is taken: each place has what was upstream. */
    memcpy(was, ink, sizeof was);
    for (j = 1; j <= TINY_H; j++)
        for (i = 1; i <= TINY_W; i++) {
            x = i - was[j][i].u;
            y = j - was[j][i].v - 0.05f;        /* and it rises a little */
            x = x < 0.5f ? 0.5f : x > TINY_W + 0.4f ? TINY_W + 0.4f : x;
            y = y < 0.5f ? 0.5f : y > TINY_H + 0.4f ? TINY_H + 0.4f : y;
            k = (int)x;
            n = (int)y;
            x -= k;
            y -= n;
            e = &was[n][k];
            f = &was[n + 1][k];
            a00 = (1.0f - x) * (1.0f - y);
            a01 = x * (1.0f - y);
            a10 = (1.0f - x) * y;
            a11 = x * y;
            q = &ink[j][i];
            q->u = 0.985f * (a00 * e[0].u + a01 * e[1].u + a10 * f[0].u + a11 * f[1].u);
            q->v = 0.985f * (a00 * e[0].v + a01 * e[1].v + a10 * f[0].v + a11 * f[1].v);
            for (k = 0; k < 3; k++) {
                w = stay * (a00 * e[0].c[k] + a01 * e[1].c[k] + a10 * f[0].c[k] + a11 * f[1].c[k]);
                q->c[k] = w > 3.0f ? 3.0f : w;
            }
        }
}

static void draw_ink(float light, float wide)
{
    static GLuint tex = 0;
    static unsigned char m[TINY_H][TINY_W][4];
    float w, h, s, t, c, size = V(P_SIZE);
    struct ink *q;
    int i, j, k, add = glIsEnabled(GL_BLEND);

    if (!rough) stir_ink();
    full_reach(wide, &w, &h);
    w *= size;
    h *= size;
    flat_view();
    c = 0.22f * light;                          /* the picture itself, dim */
    glColor3f(c * V(P_RED), c * V(P_GREEN), c * V(P_BLUE));
    picture_quad(w, h);
    for (j = 0; j < TINY_H; j++)
        for (i = 0; i < TINY_W; i++) {
            q = &ink[j + 1][i + 1];             /* fuller, but the same colour */
            c = q->c[0] > q->c[1] ? q->c[0] : q->c[1];
            if (q->c[2] > c) c = q->c[2];
            c = 255.0f / (c + 0.35f);
            for (k = 0; k < 3; k++) m[j][i][k] = (unsigned char)(c * q->c[k]);
            m[j][i][3] = 255;
        }
    if (tex == 0) {
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    }
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, TINY_W, TINY_H, GL_RGBA, GL_UNSIGNED_BYTE, m);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    c = light * (0.9f + 0.4f * beat);
    glColor3f(c, c, c);
    glBegin(GL_QUADS);
    for (i = 0; i < 4; i++) {
        s = i == 1 || i == 2 ? 1.0f : 0.0f;
        t = i >= 2 ? 1.0f : 0.0f;
        size = s;
        c = t;
        in_picture(&size, &c);
        glTexCoord2f((0.5f + size * (TINY_W - 1)) / 64.0f, (0.5f + c * (TINY_H - 1)) / 64.0f);
        glVertex2f(w * (2.0f * s - 1.0f), h * (2.0f * t - 1.0f));
    }
    glEnd();
    if (!add) glDisable(GL_BLEND);
    glBindTexture(GL_TEXTURE_2D, cur->tex);
}

/*
 * Mirror ball: each of its mirrors has a piece of the picture in it. Light
 * from it goes round the wall behind, where the picture is, and flares on a
 * beat. The amount is how light the wall is.
 */
#define BALL    15              /* rows of mirrors */

static void draw_ball(float angle, float light, float wide)
{
    static float flash[24][3];
    float turn = angle * (float)PI / 360.0f + V(P_ROTY) * (float)PI / 180.0f, ball = 0.50f * V(P_SIZE) * (1.0f + 0.05f * beat) / lens(), tc = (float)cos(V(P_ROTX) * PI / 180.0), ts = (float)sin(V(P_ROTX) * PI / 180.0), up = 0.12f, w, h, x, y, z, d, a, b, c, s, t, size, tone[3];
    float n[3], p[4][2], r0, r1, y0, y1, a0, a1, best, red = V(P_RED), green = V(P_GREEN), blue = V(P_BLUE);
    static float lamp[3][3] = { { -0.35f, 0.45f, 0.82f }, { 0.52f, 0.28f, 0.807f }, { 0.05f, -0.38f, 0.923f } };
    int i, j, k, m, count, flashes = 0, add = glIsEnabled(GL_BLEND);
    unsigned int u;

    full_reach(wide, &w, &h);
    flat_view();
    c = light * (0.05f + 0.55f * V(P_AMOUNT));
    glColor3f(c * red, c * green, c * blue);
    picture_quad(w, h);

    /* The lights on the wall, in the colours of what they fall on. */
    use_spot();
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glBegin(GL_QUADS);
    for (j = -6; j <= 6; j++) {
        a = j * 9.0f * (float)PI / 180.0f;
        for (i = 0; i < 40; i++) {
            u = (unsigned int)(j + 9) * 2654435761u ^ (unsigned int)i * 1597334677u;
            u ^= u >> 15;
            b = (i + 0.5f * (j & 1) + 0.5f * (u & 255) / 255.0f) * 2.0f * (float)PI / 40.0f + turn;
            z = (float)cos(b);
            if (z < 0.45f) continue;
            x = (float)tan(b) * 1.5f / wide * (4.0f / 3.0f);
            y = up + (float)tan(a) / z * 1.3f;
            if (x < -1.1f || x > 1.1f || y < -1.15f || y > 1.15f) continue;
            tiny_at(0.5f + 0.5f * x, 0.5f + 0.5f * y, tone);
            c = light * (0.40f + 0.60f * beat) * (0.5f + 0.5f * ((u >> 8) & 255) / 255.0f);
            glColor3f(c * red * (0.35f + tone[0]), c * green * (0.35f + tone[1]), c * blue * (0.35f + tone[2]));
            size = 0.052f / z * (1.0f + 0.35f * beat);
            glTexCoord2f(0.0f, 0.0f); glVertex2f(x - size / wide / z, y - size);
            glTexCoord2f(1.0f, 0.0f); glVertex2f(x + size / wide / z, y - size);
            glTexCoord2f(1.0f, 1.0f); glVertex2f(x + size / wide / z, y + size);
            glTexCoord2f(0.0f, 1.0f); glVertex2f(x - size / wide / z, y + size);
        }
    }
    glEnd();
    if (!add) glDisable(GL_BLEND);

    /* The ball, dark between its mirrors, and what it hangs by. */
    glDisable(GL_TEXTURE_2D);
    glColor3f(0.05f * light, 0.05f * light, 0.06f * light);
    glRectf(-0.006f / wide, up + 0.98f * ball, 0.006f / wide, 1.0f);
    glBegin(GL_TRIANGLE_FAN);
    glVertex2f(0.0f, up);
    for (i = 0; i <= 40; i++) glVertex2f(ball * (float)cos(i * PI / 20.0) / wide, up + ball * (float)sin(i * PI / 20.0));
    glEnd();
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, cur->tex);
    glBegin(GL_QUADS);
    for (j = 0; j < BALL; j++) {
        a0 = (float)PI * ((j + 0.05f) / BALL - 0.5f);
        a1 = (float)PI * ((j + 0.95f) / BALL - 0.5f);
        r0 = (float)cos(a0);
        r1 = (float)cos(a1);
        y0 = (float)sin(a0);
        y1 = (float)sin(a1);
        a = 0.5f * (a0 + a1);
        count = (int)(2.0f * BALL * (float)cos(a) + 0.5f);
        if (count < 4) count = 4;
        for (i = 0; i < count; i++) {
            b = (i + 0.5f) * 2.0f * (float)PI / count + turn;
            n[0] = (float)cos(a) * (float)sin(b);
            n[1] = (float)sin(a);
            n[2] = (float)cos(a) * (float)cos(b);
            c = n[1];
            n[1] = c * tc - n[2] * ts;
            n[2] = c * ts + n[2] * tc;
            if (n[2] < 0.04f) continue;
            d = 0.92f * (float)PI / count;
            s = (float)sin(b - d);
            t = (float)sin(b + d);
            p[0][0] = r0 * s;   p[0][1] = y0;
            p[1][0] = r0 * t;   p[1][1] = y0;
            p[2][0] = r1 * t;   p[2][1] = y1;
            p[3][0] = r1 * s;   p[3][1] = y1;
            for (m = 0; m < 4; m++)
                p[m][1] = p[m][1] * tc - (m < 2 ? r0 : r1) * (float)cos(m == 0 || m == 3 ? b - d : b + d) * ts;
            /* None is set quite straight. */
            u = (unsigned int)(j * 64 + i + 1) * 2654435761u;
            u ^= u >> 15;
            n[0] += 0.10f * ((u & 255) / 255.0f - 0.5f);
            n[1] += 0.10f * (((u >> 8) & 255) / 255.0f - 0.5f);
            for (best = 0.0f, k = 0; k < 3; k++) {
                d = n[0] * lamp[k][0] + n[1] * lamp[k][1] + n[2] * lamp[k][2];
                if (d > best) best = d;
            }
            if (best > 0.988f && flashes < 24) {
                flash[flashes][0] = ball * 0.5f * (p[0][0] + p[2][0]);
                flash[flashes][1] = up + ball * 0.5f * (p[0][1] + p[2][1]);
                flash[flashes++][2] = best > 1.0f ? 1.0f : (best - 0.988f) / 0.012f;
            }
            c = light * (0.40f + 0.60f * n[2]) * (0.75f + 0.25f * ((u >> 16) & 255) / 255.0f);
            glColor3f(c * red, c * green, c * blue);
            x = 0.5f + 0.44f * 2.0f * n[2] * n[0];
            y = 0.5f + 0.44f * 2.0f * n[2] * n[1];
            for (m = 0; m < 4; m++) {
                at_picture(there_and_back(x + (m == 1 || m == 2 ? 0.045f : -0.045f)), there_and_back(y + (m >= 2 ? 0.06f : -0.06f)));
                glVertex2f(ball * p[m][0] / wide, up + ball * p[m][1]);
            }
        }
    }
    glEnd();

    /* The mirrors that throw a lamp's light this way. */
    use_spot();
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glBegin(GL_QUADS);
    for (i = 0; i < flashes; i++) {
        c = light * flash[i][2] * (0.7f + 0.3f * beat);
        glColor3f(c, c, c);
        x = flash[i][0] / wide;
        y = flash[i][1];
        for (k = 0; k < 3; k++) {               /* round, and a cross */
            a = (k == 0 ? 0.075f : k == 1 ? 0.26f : 0.012f) * V(P_SIZE);
            b = (k == 0 ? 0.075f : k == 1 ? 0.012f : 0.26f) * V(P_SIZE);
            glTexCoord2f(0.0f, 0.0f); glVertex2f(x - a / wide, y - b);
            glTexCoord2f(1.0f, 0.0f); glVertex2f(x + a / wide, y - b);
            glTexCoord2f(1.0f, 1.0f); glVertex2f(x + a / wide, y + b);
            glTexCoord2f(0.0f, 1.0f); glVertex2f(x - a / wide, y + b);
        }
    }
    glEnd();
    if (!add) glDisable(GL_BLEND);
    glBindTexture(GL_TEXTURE_2D, cur->tex);
}

/* ---- Polyvideo: the picture in tiles that lie on a solid, after SGI's demo
 * of that name. They come loose, a beat throws them off, and they find their
 * way home; to another solid they go together. */
#define POLY_X 40
#define POLY_Y 30
static struct { float d[3], v[3]; } tile[POLY_Y][POLY_X];
static int poly_from = 0, poly_to = 0, poly_beats = 0;
static float poly_at = 1.0f, poly_rest = 0.0f;

/* The way to the next one begins. */
static void next_poly(int to)
{
    if (to == poly_to || poly_at < 0.5f) return;
    poly_from = poly_to;
    poly_to = to;
    poly_at = 0.0f;
    poly_rest = 0.0f;
}

static void burst_poly(float strength)
{
    float go = 0.045f * strength * (0.35f + V(P_AMOUNT)), x, y;
    int i, j;

    for (j = 0; j < POLY_Y; j++)
        for (i = 0; i < POLY_X; i++) {
            x = 2.0f * i / POLY_X - 1.0f;
            y = 2.0f * j / POLY_Y - 1.0f;
            tile[j][i].v[0] += go * (0.7f * x + some());
            tile[j][i].v[1] += go * (0.7f * y + some());
            tile[j][i].v[2] += go * (0.4f + 1.2f * some());
        }
    if ((int)SET(P_FORM) == IN_TURN && ++poly_beats >= 4) {
        poly_beats = 0;
        next_poly((poly_to + 1) % IN_TURN);
    }
}

/* A sixtieth of a second. */
static void move_poly(void)
{
    static unsigned int r = 1;
    float loose = V(P_AMOUNT), shake = 0.030f * loose * loose * loose, home = 0.022f - 0.012f * loose, *d, *v;
    int i, j, k, form = (int)SET(P_FORM);

    if (poly_at < 1.0f) {
        poly_at += 1.0f / 50.0f;
        if (poly_at > 1.0f) poly_at = 1.0f;
    } else if (form == IN_TURN) {               /* with no beats it goes on by itself */
        if (beat > 0.0f) poly_rest = 0.0f;
        else if ((poly_rest += 1.0f / 60.0f) > 4.0f) next_poly((poly_to + 1) % IN_TURN);
    }
    if (form != IN_TURN) next_poly(form);
    for (j = 0; j < POLY_Y; j++)
        for (i = 0; i < POLY_X; i++) {
            d = tile[j][i].d;
            v = tile[j][i].v;
            for (k = 0; k < 3; k++) {
                r = r * 1664525u + 1013904223u;
                v[k] = (v[k] + shake * ((float)(r >> 16) / 32768.0f - 1.0f) - home * d[k]) * 0.91f;
                d[k] += v[k];
            }
        }
}

/* Where the point s, t of the picture lies on a solid. */
static void poly_point(int form, float s, float t, float a, float sway, float *p)
{
    float x = 2.0f * s - 1.0f, y = 2.0f * t - 1.0f, z = 0.0f, u, v, r, c;

    switch (form) {
    case CYLINDER: case TORUS: case MANGLED: case SPHERE:       /* these go round */
        u = (float)PI * x + a;
        v = (float)PI * y;
        r = 0.88f;
        if (form == CYLINDER) {
            y *= 0.62f;
        } else if (form == SPHERE) {
            y = 0.95f * (float)sin(0.5f * v);
            r = 0.95f * (float)cos(0.5f * v);
        } else {
            c = 0.34f;
            if (form == MANGLED) c *= 1.0f + 0.45f * (float)sin(3.0f * (float)PI * x + 1.7f * a);
            y = c * (float)sin(v);
            r = 0.66f + c * (float)cos(v);
            if (form == MANGLED) y += 0.26f * (float)sin(2.0f * (float)PI * x - 1.3f * a);
        }
        p[0] = r * (float)sin(u);
        p[1] = y;
        p[2] = r * (float)cos(u);
        return;
    case FLAG:
        z = 0.20f * (0.3f + s) * (float)sin(5.5f * s + 1.2f * t - 3.0f * a);
        break;
    case BULBOUS:
        z = (0.75f + 0.20f * (float)sin(1.5f * a)) * (float)exp(-3.5f * (x * x + y * y)) - 0.2f;
        break;
    case EGG_CRATE:
        z = 0.17f * (float)sin(3.0f * PI * x + a) * (float)sin(3.0f * PI * y);
        break;
    case WOBBLY:
        u = x;
        x += 0.13f * (float)sin(4.0f * y + 2.0f * a);
        y += 0.13f * (float)sin(4.0f * u - 1.6f * a);
        z = 0.22f * (float)sin(2.5f * u + 2.0f * y + 1.8f * a);
        break;
    }
    x *= 1.12f;                 /* a sheet: it sways, for its back is no better than its edge */
    p[1] = 0.84f * y;
    c = (float)cos(sway);
    r = (float)sin(sway);
    p[0] = x * c + z * r;
    p[2] = z * c - x * r;
}

static void draw_poly(float angle, float light)
{
    static float at[POLY_Y + 1][POLY_X + 1][3];
    float a = angle * (float)PI / 180.0f, sway = 0.65f * (float)sin(0.5f * a), size = V(P_SIZE) * (1.0f + 0.12f * beat), e, c[3], *d, *p, q[3], tone[3];
    int i, j, k;

    e = poly_at * poly_at * (3.0f - 2.0f * poly_at);
    for (j = 0; j <= POLY_Y; j++)
        for (i = 0; i <= POLY_X; i++) {
            p = at[j][i];
            poly_point(poly_to, (float)i / POLY_X, (float)j / POLY_Y, a, sway, p);
            if (e >= 1.0f) continue;
            poly_point(poly_from, (float)i / POLY_X, (float)j / POLY_Y, a, sway, q);
            for (k = 0; k < 3; k++) p[k] = q[k] + (p[k] - q[k]) * e;
        }
    tone[0] = light * V(P_RED);
    tone[1] = light * V(P_GREEN);
    tone[2] = light * V(P_BLUE);
    deep_view();
    glScalef(size, size, size);
    glRotatef(22.0f, 1.0f, 0.0f, 0.0f);
    glDisable(GL_TEXTURE_2D);
    glBegin(GL_QUADS);
    for (j = 0; j < POLY_Y; j++)
        for (i = 0; i < POLY_X; i++) {
            tiny_at((i + 0.5f) / POLY_X, (j + 0.5f) / POLY_Y, c);
            glColor3f(c[0] * tone[0], c[1] * tone[1], c[2] * tone[2]);
            d = tile[j][i].d;
            for (k = 0; k < 4; k++) {
                p = at[j + (k >> 1)][i + (k == 1 || k == 2)];
                glVertex3f(p[0] + d[0], p[1] + d[1], p[2] + d[2]);
            }
        }
    glEnd();
    glEnable(GL_TEXTURE_2D);
}

/* ---- Chrome: a model of Open Inventor in a skin that mirrors the picture,
 * after SGI's demo chromeskins. The model is ~/.o2fx.iv, or else a knot. */
#define SKIN_TRIS 8000          /* a finer model is made coarser */
static struct { float p[3], n[3]; } *skin = NULL;
static int (*skin_tri)[3] = NULL;
static int skins = 0, skin_tris = 0, skin_room = 0, skin_tri_room = 0, skin_closed = 0;

static void skin_point(float x, float y, float z)
{
    if (skins == skin_room) {
        skin_room = skin_room * 2 + 1000;
        skin = realloc(skin, skin_room * sizeof *skin);
        if (skin == NULL) die("out of memory");
    }
    skin[skins].p[0] = x;
    skin[skins].p[1] = y;
    skin[skins++].p[2] = z;
}

static void skin_face(int a, int b, int c)
{
    if (a < 0 || b < 0 || c < 0 || a >= skins || b >= skins || c >= skins || a == b || b == c || a == c) return;
    if (skin_tris == skin_tri_room) {
        skin_tri_room = skin_tri_room * 2 + 1000;
        skin_tri = realloc(skin_tri, skin_tri_room * sizeof *skin_tri);
        if (skin_tri == NULL) die("out of memory");
    }
    skin_tri[skin_tris][0] = a;
    skin_tri[skin_tris][1] = b;
    skin_tri[skin_tris++][2] = c;
}

/* The next word, number or bracket of an Inventor file. */
static int iv_word(FILE *f, char *t, int room)
{
    int c, n = 0;

    for (;;) {
        c = getc(f);
        if (c == '#') while (c != '\n' && c != EOF) c = getc(f);
        else if (c == '"') while ((c = getc(f)) != '"' && c != EOF) if (c == '\\') (void)getc(f);
        if (c == EOF) return 0;
        if (c != '"' && c != ',' && !isspace(c)) break;
    }
    t[n++] = (char)c;
    if (strchr("{}[]", c) == NULL) {
        while ((c = getc(f)) != EOF && !isspace(c) && strchr(",{}[]\"#", c) == NULL) if (n < room - 1) t[n++] = (char)c;
        if (c != EOF) ungetc(c, f);
    }
    t[n] = 0;
    return 1;
}

/* Faces and strips of triangles, with the points they name; where a model
 * moves its parts about with transforms, that is not followed. */
static int read_skin(FILE *f)
{
    enum { OTHER, FACES, STRIPS };
    char t[64];
    float *at = NULL;
    int *list = NULL, points = 0, lists = 0, at_room = 0, list_room = 0, kind = OTHER, deep = 0, kind_deep = 0, i, k, base, many;

    skins = skin_tris = 0;
    if (fgets(t, sizeof t, f) == NULL || strncmp(t, "#Inventor", 9) != 0 || strstr(t, "ascii") == NULL) return 0;
    while (iv_word(f, t, sizeof t)) {
        if (t[0] == '{') {
            deep++;
        } else if (t[0] == '}') {
            if (--deep == kind_deep && kind != OTHER) {
                base = skins;
                for (i = 0; i + 2 < points; i += 3) skin_point(at[i], at[i + 1], at[i + 2]);
                for (i = k = 0; i < lists; i++) {               /* k: where this one began */
                    if (list[i] < 0) {
                        k = i + 1;
                    } else if (i >= k + 2) {
                        if (kind == FACES) skin_face(base + list[k], base + list[i - 1], base + list[i]);
                        else if ((i - k) & 1) skin_face(base + list[i - 1], base + list[i - 2], base + list[i]);
                        else skin_face(base + list[i - 2], base + list[i - 1], base + list[i]);
                    }
                }
                kind = OTHER;
            }
        } else if (strcmp(t, "IndexedFaceSet") == 0 || strcmp(t, "IndexedTriangleStripSet") == 0) {
            kind = t[7] == 'F' ? FACES : STRIPS;
            kind_deep = deep;
            lists = 0;
        } else if (strcmp(t, "point") == 0 || strcmp(t, "vertex") == 0) {
            if (!iv_word(f, t, sizeof t) || t[0] != '[') continue;
            points = 0;
            while (iv_word(f, t, sizeof t) && t[0] != ']') {
                if (points == at_room && (at = realloc(at, (at_room = at_room * 2 + 3000) * sizeof *at)) == NULL) die("out of memory");
                at[points++] = (float)atof(t);
            }
        } else if (strcmp(t, "coordIndex") == 0) {
            if (!iv_word(f, t, sizeof t)) break;
            many = t[0] == '[';
            lists = 0;
            while (many && iv_word(f, t, sizeof t) && t[0] != ']') {
                if (lists == list_room && (list = realloc(list, (list_room = list_room * 2 + 3000) * sizeof *list)) == NULL) die("out of memory");
                list[lists++] = atoi(t);
            }
        }
    }
    free(at);
    free(list);
    return skin_tris > 0;
}

static int open_skin(char *name)
{
    char head[24], call[1100];
    FILE *f = fopen(name, "r");
    int n, done;

    if (f == NULL) return 0;
    n = (int)fread(head, 1, sizeof head - 1, f);
    head[n < 0 ? 0 : n] = 0;
    if (strstr(head, "binary") == NULL) {
        rewind(f);
        done = read_skin(f);
        fclose(f);
        return done;
    }
    fclose(f);
    if (strchr(name, '\'') != NULL || strlen(name) > 1000) return 0;
    sprintf(call, "/usr/sbin/ivcat '%s' 2>/dev/null", name);    /* IRIX makes text of it */
    if ((f = popen(call, "r")) == NULL) return 0;
    done = read_skin(f);
    pclose(f);
    return done;
}

static void knot_at(double u, float *p)
{
    double r = 2.0 + cos(1.5 * u);

    p[0] = (float)(r * cos(u));
    p[1] = (float)(r * sin(u));
    p[2] = (float)(1.25 * sin(1.5 * u));
}

/* A trefoil, twice round. */
static void make_knot(void)
{
    enum { KNOT_LONG = 120, KNOT_ROUND = 12 };
    float a[3], b[3], d[3], n[3], m[3], l;
    int i, j, k, i1, j1;

    skins = skin_tris = 0;
    for (i = 0; i < KNOT_LONG; i++) {
        knot_at(4.0 * PI * i / KNOT_LONG, a);
        knot_at(4.0 * PI * (i + 0.1) / KNOT_LONG, b);
        for (k = 0; k < 3; k++) d[k] = b[k] - a[k];
        l = (float)sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        for (k = 0; k < 3; k++) d[k] /= l;
        n[0] = d[1];            /* across it, and level */
        n[1] = -d[0];
        l = (float)sqrt(n[0] * n[0] + n[1] * n[1]);
        n[0] /= l;
        n[1] /= l;
        m[0] = -d[2] * n[1];
        m[1] = d[2] * n[0];
        m[2] = d[0] * n[1] - d[1] * n[0];
        for (j = 0; j < KNOT_ROUND; j++) {
            float c = 0.62f * (float)cos(2.0 * PI * j / KNOT_ROUND), s = 0.62f * (float)sin(2.0 * PI * j / KNOT_ROUND);

            skin_point(a[0] + c * n[0] + s * m[0], a[1] + c * n[1] + s * m[1], a[2] + s * m[2]);
        }
    }
    for (i = 0; i < KNOT_LONG; i++)
        for (j = 0; j < KNOT_ROUND; j++) {
            i1 = (i + 1) % KNOT_LONG;
            j1 = (j + 1) % KNOT_ROUND;
            skin_face(i * KNOT_ROUND + j, i1 * KNOT_ROUND + j, i1 * KNOT_ROUND + j1);
            skin_face(i * KNOT_ROUND + j, i1 * KNOT_ROUND + j1, i * KNOT_ROUND + j1);
        }
}

/* In the middle, and one from there to its farthest point. */
static void centre_skin(void)
{
    float low[3], high[3], far = 0.0f, d, e;
    int i, k;

    for (k = 0; k < 3; k++) {
        low[k] = high[k] = skin[0].p[k];
        for (i = 1; i < skins; i++) {
            if (skin[i].p[k] < low[k]) low[k] = skin[i].p[k];
            if (skin[i].p[k] > high[k]) high[k] = skin[i].p[k];
        }
    }
    for (i = 0; i < skins; i++) {
        for (d = 0.0f, k = 0; k < 3; k++) {
            e = skin[i].p[k] -= 0.5f * (low[k] + high[k]);
            d += e * e;
        }
        if (d > far) far = d;
    }
    far = far > 0.0f ? 1.0f / (float)sqrt(far) : 1.0f;
    for (i = 0; i < skins; i++) for (k = 0; k < 3; k++) skin[i].p[k] *= far;
}

/* Points in one cell of a grid become one. */
static void join_skin(int cells)
{
    int size = 1, i, k, h, n = 0, t[3], *slot, *to, *count;
    unsigned int key[3], (*was)[3];

    while (size < 2 * skins) size *= 2;
    slot = malloc(size * sizeof *slot);
    to = malloc(skins * sizeof *to);
    count = malloc(skins * sizeof *count);
    was = malloc(skins * sizeof *was);
    if (slot == NULL || to == NULL || count == NULL || was == NULL) die("out of memory");
    for (i = 0; i < size; i++) slot[i] = -1;
    for (i = 0; i < skins; i++) {
        for (k = 0; k < 3; k++) key[k] = (unsigned int)((skin[i].p[k] + 1.0f) * 0.5f * cells + 0.5f);
        h = (int)((key[0] * 73856093u ^ key[1] * 19349663u ^ key[2] * 83492791u) & (unsigned int)(size - 1));
        while (slot[h] >= 0 && memcmp(was[slot[h]], key, sizeof key) != 0) h = (h + 1) & (size - 1);
        if (slot[h] < 0) {      /* n is never past i, so this one is free */
            slot[h] = n;
            memcpy(was[n], key, sizeof key);
            count[n] = 1;
            for (k = 0; k < 3; k++) skin[n].p[k] = skin[i].p[k];
            to[i] = n++;
        } else {
            to[i] = slot[h];
            count[slot[h]]++;
            for (k = 0; k < 3; k++) skin[slot[h]].p[k] += skin[i].p[k];
        }
    }
    for (i = 0; i < n; i++) for (k = 0; k < 3; k++) skin[i].p[k] /= count[i];
    skins = n;
    n = skin_tris;
    skin_tris = 0;
    for (i = 0; i < n; i++) {
        for (k = 0; k < 3; k++) t[k] = to[skin_tri[i][k]];
        skin_face(t[0], t[1], t[2]);
    }
    free(slot);
    free(to);
    free(count);
    free(was);
}

/* The triangle that has the edge from a to b and is not drawn yet. */
static int skin_beside(int *first, int *next, char *used, int a, int b, int *other)
{
    int e, t, k;

    for (e = first[a]; e >= 0; e = next[e]) {
        t = e / 3;
        k = e % 3;
        if (skin_tri[t][(k + 1) % 3] == b && (used == NULL || !used[t])) {
            *other = skin_tri[t][(k + 2) % 3];
            return t;
        }
    }
    return -1;
}

/* The corners of the triangles by the point they are at. */
static void skin_corners(int **first, int **next)
{
    int i;

    *first = malloc(skins * sizeof **first);
    *next = malloc(3 * skin_tris * sizeof **next);
    if (*first == NULL || *next == NULL) die("out of memory");
    for (i = 0; i < skins; i++) (*first)[i] = -1;
    for (i = 0; i < 3 * skin_tris; i++) {
        (*next)[i] = (*first)[skin_tri[i / 3][i % 3]];
        (*first)[skin_tri[i / 3][i % 3]] = i;
    }
}

/* Which way it faces at every point, and that it does so outwards. Where it
 * has a sharp edge a point becomes several, each with its own way. */
static void light_skin(void)
{
    enum { MANY = 64 };
    float u[3], v[3], *a, *b, *c, (*face)[4], l, inside = 0.0f;
    int *first, *next, corner[MANY], part[MANY], i, j, k, m, n, e, more, parts, points, open = 0;

    if ((face = malloc(skin_tris * sizeof *face)) == NULL) die("out of memory");
    for (i = 0; i < skin_tris; i++) {
        a = skin[skin_tri[i][0]].p;
        b = skin[skin_tri[i][1]].p;
        c = skin[skin_tri[i][2]].p;
        for (k = 0; k < 3; k++) {
            u[k] = b[k] - a[k];
            v[k] = c[k] - a[k];
        }
        for (l = 0.0f, k = 0; k < 3; k++) {
            face[i][k] = u[(k + 1) % 3] * v[(k + 2) % 3] - u[(k + 2) % 3] * v[(k + 1) % 3];
            inside += face[i][k] * a[k];
            l += face[i][k] * face[i][k];
        }
        face[i][3] = (float)sqrt(l);            /* twice its size */
    }
    for (i = 0; i < skin_tris && inside < 0.0f; i++) {
        k = skin_tri[i][0];
        skin_tri[i][0] = skin_tri[i][1];
        skin_tri[i][1] = k;
        for (k = 0; k < 3; k++) face[i][k] = -face[i][k];
    }
    skin_corners(&first, &next);
    for (i = 0; i < skin_tris; i++)
        for (k = 0; k < 3; k++) if (skin_beside(first, next, NULL, skin_tri[i][(k + 1) % 3], skin_tri[i][k], &j) < 0) open++;
    skin_closed = open * 50 < skin_tris;        /* then its back is never seen */
    points = skins;
    for (i = 0; i < points; i++) {
        for (n = 0, e = first[i]; e >= 0 && n < MANY; e = next[e]) {
            part[n] = -1;
            corner[n++] = e;
        }
        for (parts = 0; ; parts++) {
            for (j = 0; j < n && part[j] >= 0; j++) ;
            if (j == n) break;
            part[j] = parts;
            do {                /* with all that bend little from one that is in it */
                for (more = 0, j = 0; j < n; j++)
                    for (k = 0; k < n && part[j] < 0; k++) {
                        if (part[k] != parts) continue;
                        a = face[corner[j] / 3];
                        b = face[corner[k] / 3];
                        if (a[0] * b[0] + a[1] * b[1] + a[2] * b[2] >= 0.80f * a[3] * b[3]) part[j] = parts, more = 1;
                    }
            } while (more);
            m = i;
            if (parts > 0) {
                m = skins;
                skin_point(skin[i].p[0], skin[i].p[1], skin[i].p[2]);
            }
            for (k = 0; k < 3; k++) skin[m].n[k] = 0.0f;
            for (j = 0; j < n; j++) {
                if (part[j] != parts) continue;
                skin_tri[corner[j] / 3][corner[j] % 3] = m;
                for (k = 0; k < 3; k++) skin[m].n[k] += face[corner[j] / 3][k];
            }
            a = skin[m].n;
            l = (float)sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
            for (k = 0; k < 3; k++) a[k] = l > 0.0f ? a[k] / l : k == 2;
        }
        if (n == 0) skin[i].n[0] = skin[i].n[1] = 0.0f, skin[i].n[2] = 1.0f;
    }
    free(first);
    free(next);
    free(face);
}

static void load_skin(void)
{
    char name[1040], *home = getenv("HOME");
    int cells;

    name[0] = 0;
    if (home != NULL && strlen(home) < 1000) sprintf(name, "%s/.o2fx.iv", home);
    if (!open_skin(name)) make_knot();
    centre_skin();
    join_skin(2000);            /* only those that are the same */
    for (cells = 90; skin_tris > SKIN_TRIS && cells > 8; cells = cells * 7 / 8) join_skin(cells);
    if (skin_tris < 1) {
        make_knot();
        centre_skin();
    }
    light_skin();
}

static void skin_vertex(int i)
{
    glNormal3fv(skin[i].n);
    glVertex3fv(skin[i].p);
}

/* All of it, in strips as long as they come. */
static void list_skin(void)
{
    int *first, *next, i, k, a, b, c, t, n;
    char *used = calloc(skin_tris, 1);

    if (used == NULL) die("out of memory");
    skin_corners(&first, &next);
    for (i = 0; i < skin_tris; i++) {
        if (used[i]) continue;
        used[i] = 1;
        /* Begin so that it goes on, if it can. */
        for (k = 0; k < 2; k++) if (skin_beside(first, next, used, skin_tri[i][(k + 2) % 3], skin_tri[i][(k + 1) % 3], &c) >= 0) break;
        a = skin_tri[i][(k + 1) % 3];
        b = skin_tri[i][(k + 2) % 3];
        glBegin(GL_TRIANGLE_STRIP);
        skin_vertex(skin_tri[i][k % 3]);
        skin_vertex(a);
        skin_vertex(b);
        for (n = 1; ; n++) {
            t = n & 1 ? skin_beside(first, next, used, b, a, &c) : skin_beside(first, next, used, a, b, &c);
            if (t < 0) break;
            used[t] = 1;
            skin_vertex(c);
            a = b;
            b = c;
        }
        glEnd();
    }
    free(first);
    free(next);
    free(used);
}

static void draw_skin(float angle, float light)
{
    static GLuint list = 0;
    static float from[4] = { -0.36f, 0.48f, 0.80f, 0.0f }, none[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    float size = V(P_SIZE) * (1.0f + 0.14f * beat) * 1.05f, m[16], own[4], lit[4], hot[4], s0 = 0.02f, t0 = 0.02f, s1 = 0.98f, t1 = 0.02f, s2 = 0.02f, t2 = 0.98f;
    int i;

    if (list == 0) {
        if (skin == NULL) load_skin();
        list = glGenLists(1);
        glNewList(list, GL_COMPILE);
        list_skin();
        glEndList();
    }
    /* The machine finds what every point mirrors; this puts the picture there. */
    spot_of(&s0, &t0);
    spot_of(&s1, &t1);
    spot_of(&s2, &t2);
    memset(m, 0, sizeof m);
    m[0] = s1 - s0;
    m[1] = t1 - t0;
    m[4] = s2 - s0;
    m[5] = t2 - t0;
    m[12] = s0;
    m[13] = t0;
    m[10] = m[15] = 1.0f;
    glMatrixMode(GL_TEXTURE);
    glLoadMatrixf(m);
    glTexGeni(GL_S, GL_TEXTURE_GEN_MODE, GL_SPHERE_MAP);
    glTexGeni(GL_T, GL_TEXTURE_GEN_MODE, GL_SPHERE_MAP);
    glEnable(GL_TEXTURE_GEN_S);
    glEnable(GL_TEXTURE_GEN_T);

    own[0] = light * V(P_RED);
    own[1] = light * V(P_GREEN);
    own[2] = light * V(P_BLUE);
    own[3] = lit[3] = hot[3] = 1.0f;
    for (i = 0; i < 3; i++) {
        lit[i] = 0.45f * own[i];
        hot[i] = 0.6f * light;
        own[i] *= 0.68f;
    }
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glLightfv(GL_LIGHT0, GL_POSITION, from);
    glMaterialfv(GL_FRONT_AND_BACK, GL_EMISSION, own);
    glMaterialfv(GL_FRONT_AND_BACK, GL_AMBIENT, none);
    glMaterialfv(GL_FRONT_AND_BACK, GL_DIFFUSE, lit);
    glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, hot);
    glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS, 40.0f);
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    glEnable(GL_NORMALIZE);
    if (skin_closed) glEnable(GL_CULL_FACE);

    deep_view();
    glScalef(size, size, size);
    glRotatef(70.0f * V(P_AMOUNT) * (float)sin(angle * PI / 260.0), 1.0f, 0.0f, 0.0f);
    glRotatef(angle, 0.0f, 1.0f, 0.0f);
    glCallList(list);

    glDisable(GL_CULL_FACE);
    glDisable(GL_NORMALIZE);
    glDisable(GL_LIGHTING);
    glDisable(GL_TEXTURE_GEN_S);
    glDisable(GL_TEXTURE_GEN_T);
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
}

static void draw_shape(int shape, float angle)
{
    static float face[6][4] = {
        { 0, 0, 1, 0 }, { 90, 0, 1, 0 }, { 180, 0, 1, 0 }, { 270, 0, 1, 0 }, { 90, 1, 0, 0 }, { -90, 1, 0, 0 }
    };
    float size = V(P_SIZE) * (1.0f + 0.12f * beat), light = V(P_BRIGHT) * cur_light, wide = (float)win_w / win_h;
    int i;

    glColor3f(light * V(P_RED), light * V(P_GREEN), light * V(P_BLUE));
    glBindTexture(GL_TEXTURE_2D, cur->tex);
    onto(WIDE);
    switch (shape) {
    case FULL:                     /* full */
        flat_view();
        if (!CUT) picture_quad(size, size);
        else if (wide < WIDE) picture_quad(size, size * wide / WIDE);
        else picture_quad(size * WIDE / wide, size);
        break;
    case CUBE:                     /* cube */
        deep_view();
        glScalef(size * 0.7f, size * 0.7f, size * 0.7f);
        glRotatef(20.0f + angle * V(P_AMOUNT), 1.0f, 0.0f, 0.0f);
        glRotatef(angle, 0.0f, 1.0f, 0.0f);
        glEnable(GL_CULL_FACE);
        onto(1.0f);
        for (i = 0; i < 6; i++) {
            glPushMatrix();
            glRotatef(face[i][0], face[i][1], face[i][2], face[i][3]);
            glTranslatef(0.0f, 0.0f, 1.0f + 0.55f * beat);      /* it comes apart */
            picture_quad(1.0f, 1.0f);
            glPopMatrix();
        }
        glDisable(GL_CULL_FACE);
        break;
    case KALEIDOSCOPE:
        flat_view();
        glScalef(size, size, 1.0f);
        onto(1.0f);
        draw_kaleidoscope(angle);
        break;
    case MORPH:
        onto(4.0f / 3.0f);
        draw_metal(light);
        break;
    case RIBBONS:
        draw_ribbons(angle, light);
        break;
    case RUBBER:
        deep_view();
        glScalef(size * 0.9f, size * 0.9f, size * 0.9f);
        draw_rubber(angle, light);
        break;
    case LAKE:
        draw_lake(angle, light, wide);
        break;
    case AURORA:
        if (have_half && !rough) draw_half(cur_light);
        else draw_aurora(angle, light);
        break;
    case SLITS:
        if (past_count[past_from] > 0) draw_slits(angle, light, wide);
        break;
    case BLOCK:
        if (past_count[past_from] > 0) draw_block(angle, light);
        break;
    case PARTICLES:
        draw_particles(angle, light);
        break;
    case FAN:
        draw_blades(angle, light);
        break;
    case NET:
        draw_net(angle, light);
        break;
    case MESH:
        draw_mesh(angle, light);
        break;
    case CITY:
        draw_city(angle, light);
        break;
    case SHATTER:
        draw_glass(light, wide);
        break;
    case WORMHOLE:
        draw_hole(angle, light);
        break;
    case INK:
        draw_ink(light, wide);
        break;
    case BALLS:
        draw_ball(angle, light, wide);
        break;
    case POLY:
        draw_poly(angle, light);
        break;
    case CHROME:
        onto(4.0f / 3.0f);
        draw_skin(angle, light);
        break;
    case TITLES:
        draw_titles(angle, light);
        break;
    }
}

/* A field where its lines belong: a quarter of a field's line up or down from
 * the middle, or the picture bobs. */
static void draw_field(int shape, int k, float light, float angle)
{
    cur = &field[k];
    cur_light = light;
    cur_line = k == HD ? 0.0f : k == (ON(P_SWAP) ? 1 : 0) ? 0.25f : -0.25f;
    draw_shape(shape, angle);
}

/* The newest field; or, smooth, both at half light each, so that a thin line
 * that only one of them has does not flicker. */
static void draw_one(int shape, float light, int add, float angle)
{
    int is_metal = shape == MORPH, deep = is_metal || shape == SHATTER || shape == RUBBER || shape == BLOCK || shape == NET || shape == MESH || shape == CITY || shape == TITLES || shape == CHROME || shape == POLY;
    int many = shape == SHATTER || shape == WORMHOLE || shape == TITLES || shape == MORPH || shape == CHROME || shape == RIBBONS || shape == AURORA || uses_past(shape) || uses_tiny(shape);     /* one field does */
    int k = hd && field[HD].have ? HD : newest;

    if (!node_feed && !field[k].have) return;
    if (deep) {                 /* what folds over itself */
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glClear(GL_DEPTH_BUFFER_BIT);
    }
    if (is_metal) shape_morph(angle);
    glBlendFunc(GL_ONE, GL_ONE);
    if (add) glEnable(GL_BLEND);
    if (node_feed) {
        cur = &node_pic;
        cur_light = light;
        cur_line = 0.0f;
        draw_shape(shape, angle);
    } else if (k != HD && !many && !rough && ON(P_SMOOTH) && field[0].have && field[1].have) {
        draw_field(shape, 0, 0.5f * light, angle);
        glEnable(GL_BLEND);
        draw_field(shape, 1, 0.5f * light, angle);
    } else {
        draw_field(shape, k, light, angle);
    }
    glDisable(GL_BLEND);
    if (is_metal) draw_shine(light * V(P_BRIGHT));
    glDisable(GL_DEPTH_TEST);
}

/* ---- Glow: the picture drawn small, its lights kept, blurred, and laid over
 * the whole. Small, it costs little. */
static void glow_quad(float dx, float dy)
{
    float s = (float)GLOW_W / glow_w, t = (float)GLOW_H / glow_h;

    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 0.0f); glVertex2f(-1.0f + dx, -1.0f + dy);
    glTexCoord2f(s, 0.0f);    glVertex2f(1.0f + dx, -1.0f + dy);
    glTexCoord2f(s, t);       glVertex2f(1.0f + dx, 1.0f + dy);
    glTexCoord2f(0.0f, t);    glVertex2f(-1.0f + dx, 1.0f + dy);
    glEnd();
}

static void take_glow(GLuint tex)
{
    glReadBuffer(target);
    glBindTexture(GL_TEXTURE_2D, tex);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, GLOW_W, GLOW_H);
}

static void draw_effect(float angle)
{
    int shape = (int)V(P_SHAPE);

    if (melted >= 1.0f) {
        draw_one(shape, 1.0f, 0, angle);
    } else {
        draw_one(last_shape, 1.0f - melted, 0, angle);
        draw_one(shape, melted, 1, angle);
    }
}

/* ---------------------------------------------------------------- nodes */

/* Six small pictures, each made from others: the video, the effect of the
 * panel, or a node. They are drawn in order in the corner of the buffer and
 * kept as textures. A node that takes a later one, or itself, gets the
 * picture before: that is how feedback is made. Only those the output needs
 * are drawn. */
#define OLD_AT(i, k) (NODES + 1 + 2 * (i) + (k))         /* what a node got a moment ago, and before that */
static GLuint node_tex[3 * NODES + 1];
static int node_have[3 * NODES + 1], node_w = 0, node_h = 0, node_tw, node_th;
static double node_held[NODES];

#define N_KIND(i) ((int)SET(P_NODE + NODE_HAS * (i)))
#define N_A(i) through((int)SET(P_NODE + NODE_HAS * (i) + 1))
#define N_B(i) through((int)SET(P_NODE + NODE_HAS * (i) + 2))

/* A node that is off hands on what it gets. */
static int through(int in)
{
    int n;

    if (in == IN_NONE) return in;
    for (n = 0; n < NODES && in >= IN_NODE && in < IN_NONE && N_KIND(in - IN_NODE) == NODE_OFF; n++)
        in = (int)SET(P_NODE + NODE_HAS * (in - IN_NODE) + 1);
    return in >= IN_NODE && in < IN_NONE && N_KIND(in - IN_NODE) == NODE_OFF ? IN_NONE : in;     /* they went in a ring */
}

/* What the output is made from: IN_EFFECT is o2fx without nodes. */
static int shown_in(void)
{
    int i = (int)SET(P_OUT);

    if (i == OUT_EFFECT) return IN_EFFECT;
    if (i == OUT_VIDEO) return IN_VIDEO;
    if (i == OUT_NONE) return IN_NONE;
    if (i > 0) return through(IN_NODE + i - 1);
    for (i = NODES - 1; i >= 0; i--) if (N_KIND(i) != NODE_OFF) return IN_NODE + i;
    return IN_EFFECT;
}


static void need(int in)
{
    int i = in - IN_NODE, k;

    if (in == IN_EFFECT) node_need[NODES] = 1;
    if (i < 0 || in == IN_NONE || node_need[i]) return;
    node_need[i] = 1;
    for (k = 0; k < ins_of(N_KIND(i)); k++) need(through((int)SET(IN_AT(i, k))));
    node_order[node_count++] = i;
}

static void plan_nodes(void)
{
    int i, in = shown_in();

    for (i = 0; i <= NODES; i++) node_need[i] = 0;
    node_count = 0;
    if (in != IN_EFFECT) need(in);
    for (i = 0; i < NODES; i++) if (!node_need[i]) node_have[i] = node_have[OLD_AT(i, 0)] = node_have[OLD_AT(i, 1)] = 0;        /* it would show what it had long ago */
}

/* Get ready to draw from a source, this light. Returns 0 when it has no picture yet. */
static int from_in(int in, float r, float g, float b)
{
    int k = hd && field[HD].have ? HD : newest, n = in == IN_EFFECT ? NODES : in >= INS ? in - INS : in - IN_NODE;        /* from INS on, by its texture */

    if (in == IN_NONE) return 0;
    glEnable(GL_TEXTURE_2D);
    if (in == IN_VIDEO) {
        if (!field[k].have) return 0;
        cur = &field[k];
        cur_line = k == HD ? 0.0f : k == (ON(P_SWAP) ? 1 : 0) ? 0.25f : -0.25f;
        onto((float)win_w / win_h);
        glColor3f(r * V(P_BRIGHT) * V(P_RED), g * V(P_BRIGHT) * V(P_GREEN), b * V(P_BRIGHT) * V(P_BLUE));
    } else {
        if (!node_have[n]) return 0;
        node_pic.tex = node_tex[n];
        node_pic.w = node_w;
        node_pic.h = node_h;
        node_pic.tex_w = node_tw;
        node_pic.tex_h = node_th;
        node_pic.have = 1;
        cur = &node_pic;
        onto(WIDE);
        glColor3f(r, g, b);
    }
    glBindTexture(GL_TEXTURE_2D, cur->tex);
    return 1;
}

/* A source over the whole of the picture. */
static void put_in(int in, float light)
{
    if (from_in(in, light, light, light)) picture_quad(1.0f, 1.0f);
}

/* A plain grey over all, as the blending has it. */
static void put_grey(float c)
{
    glDisable(GL_TEXTURE_2D);
    glColor3f(c, c, c);
    glRectf(-1.0f, -1.0f, 1.0f, 1.0f);
    glEnable(GL_TEXTURE_2D);
}

static void put_part(float x0, float y0, float x1, float y1, float s0, float t0, float s1, float t1)
{
    glBegin(GL_QUADS);
    at_picture(s0, t0); glVertex2f(x0, y0);
    at_picture(s1, t0); glVertex2f(x1, y0);
    at_picture(s1, t1); glVertex2f(x1, y1);
    at_picture(s0, t1); glVertex2f(x0, y1);
    glEnd();
}

/* B over the side of a line that goes across as `amount` goes up. */
static void put_side(int in, float amount, float turn)
{
    static float corner[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
    float c = (float)cos(PI * turn), d = (float)sin(PI * turn), far = (2.0f * amount - 1.0f) * ((float)fabs(c) + (float)fabs(d)), e[4], x, y, u;
    int i, j;

    if (!from_in(in, 1.0f, 1.0f, 1.0f)) return;
    for (i = 0; i < 4; i++) e[i] = corner[i][0] * c + corner[i][1] * d - far;
    glBegin(GL_POLYGON);
    for (i = 0; i < 4; i++) {
        j = (i + 1) & 3;
        if (e[i] <= 0.0f) {
            at_picture(0.5f + 0.5f * corner[i][0], 0.5f + 0.5f * corner[i][1]);
            glVertex2f(corner[i][0], corner[i][1]);
        }
        if ((e[i] <= 0.0f) != (e[j] <= 0.0f)) {
            u = e[i] / (e[i] - e[j]);
            x = corner[i][0] + u * (corner[j][0] - corner[i][0]);
            y = corner[i][1] + u * (corner[j][1] - corner[i][1]);
            at_picture(0.5f + 0.5f * x, 0.5f + 0.5f * y);
            glVertex2f(x, y);
        }
    }
    glEnd();
}

static void soften(int in, float amount)
{
    static float way[4][2] = { { 1, 1 }, { -1, 1 }, { 1, -1 }, { -1, -1 } };
    int round, i, x, y;
    float far, s, t;

    if (amount < 0.02f || win_w < GLOW_W || win_h < GLOW_H) {
        put_in(in, 1.0f);
        return;
    }
    if (!from_in(in, 1.0f, 1.0f, 1.0f)) return;
    /* Its mirror image goes round it, for the edges to run into. */
    glViewport(0, 0, GLOW_W, GLOW_H);
    glScalef(0.8f, 0.8f, 1.0f);
    for (y = -1; y <= 1; y++)
        for (x = -1; x <= 1; x++)
            put_part(2.0f * x - 1.0f, 2.0f * y - 1.0f, 2.0f * x + 1.0f, 2.0f * y + 1.0f,
                     (float)(x & 1), (float)(y & 1), 1.0f - (x & 1), 1.0f - (y & 1));
    flat_view();
    take_glow(tex_glow);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    for (round = 0; round < 3; round++) {
        far = amount * (1.0f + round) * 1.6f;
        glClear(GL_COLOR_BUFFER_BIT);
        glColor3f(0.25f, 0.25f, 0.25f);
        for (i = 0; i < 4; i++) glow_quad(way[i][0] * far * 2.0f / GLOW_W, way[i][1] * far * 2.0f / GLOW_H);
        take_glow(tex_glow);
    }
    glDisable(GL_BLEND);
    glViewport(0, 0, win_w, win_h);
    glColor3f(1.0f, 1.0f, 1.0f);
    s = (float)GLOW_W / glow_w;
    t = (float)GLOW_H / glow_h;
    glBegin(GL_QUADS);
    glTexCoord2f(0.1f * s, 0.1f * t); glVertex2f(-1.0f, -1.0f);
    glTexCoord2f(0.9f * s, 0.1f * t); glVertex2f(1.0f, -1.0f);
    glTexCoord2f(0.9f * s, 0.9f * t); glVertex2f(1.0f, 1.0f);
    glTexCoord2f(0.1f * s, 0.9f * t); glVertex2f(-1.0f, 1.0f);
    glEnd();
}

static void take_node(int i);

/* What follows is image processing with nothing but blending, which the O2
 * does in hardware: a picture turned to its negative, others added to it and
 * turned back is the one less the others. */
static void turn_over(void)
{
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE_MINUS_DST_COLOR, GL_ZERO);
    put_grey(1.0f);
    glBlendFunc(GL_ONE, GL_ONE);
}

/* What is there times c, up to 2. */
static void times(float c)
{
    glEnable(GL_BLEND);
    if (c <= 1.0f) {
        glBlendFunc(GL_DST_COLOR, GL_ZERO);
        put_grey(c);
    } else {
        glBlendFunc(GL_DST_COLOR, GL_ONE);
        put_grey(c - 1.0f);
    }
    glBlendFunc(GL_ONE, GL_ONE);
}

/* How far it stands out from the middle grey, c times over. */
static void stronger(float c)
{
    float by;

    for (; c > 1.01f; c /= by) {
        by = c > 2.0f ? 2.0f : c;
        turn_over();
        put_grey(0.5f * (by - 1.0f) / by);
        turn_over();
        times(by);
    }
}

/* Twice as far from the middle grey. */
static void harder(void)
{
    stronger(2.0f);
}

/* A source so many points to the side. What it leaves free at the edge is
 * filled with the source where it was, or there would be a frame. */
static void put_beside(int in, float light, int dx, int dy)
{
    float x[3], y[3], sx[2], sy[2], u = (float)dx / win_w, v = (float)dy / win_h;
    int i, j;

    if (!from_in(in, light, light, light)) return;
    x[0] = y[0] = 0.0f;
    x[2] = y[2] = 1.0f;
    x[1] = dx >= 0 ? u : 1.0f + u;
    y[1] = dy >= 0 ? v : 1.0f + v;
    sx[0] = dx >= 0 ? 0.0f : -u;
    sx[1] = dx >= 0 ? -u : 0.0f;
    sy[0] = dy >= 0 ? 0.0f : -v;
    sy[1] = dy >= 0 ? -v : 0.0f;
    for (j = 0; j < 2; j++)
        for (i = 0; i < 2; i++)
            if (x[i + 1] > x[i] && y[j + 1] > y[j])
                put_part(2.0f * x[i] - 1.0f, 2.0f * y[j] - 1.0f, 2.0f * x[i + 1] - 1.0f, 2.0f * y[j + 1] - 1.0f,
                         x[i] + sx[i], y[j] + sy[j], x[i + 1] + sx[i], y[j + 1] + sy[j]);
}

/* Added: the mean of the four points so far off, times `light`. */
static void put_round(int in, float light, int far)
{
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    put_beside(in, 0.25f * light, far, 0);
    put_beside(in, 0.25f * light, -far, 0);
    put_beside(in, 0.25f * light, 0, far);
    put_beside(in, 0.25f * light, 0, -far);
}

/* Where a picture is lighter than what is round it: Laplace's edges. */
static void find_edges(int in, int far, float gain)
{
    put_in(in, 1.0f);
    turn_over();
    put_round(in, 1.0f, far);
    turn_over();
    for (; gain > 1.0f; gain *= 0.5f) times(gain > 2.0f ? 2.0f : gain);
}

/* With nothing in B, some nodes work on A and what A was: from `wait` to twice
 * that ago, so it is never the picture itself, or with `move` at its end the
 * first there was, as in SGI's demo. Returns where that is. */
static int moment_ago(int i, int in, float move)
{
    float wait = move > 0.98f ? 1e9f : 0.05f + 0.475f * (move + 1.0f);
    static double taken[NODES];
    static int at[NODES];

    if (!node_have[OLD_AT(i, 0)] || now() - taken[i] >= wait) {
        if (node_have[OLD_AT(i, 0)]) at[i] = !at[i];
        put_in(in, 1.0f);
        take_node(OLD_AT(i, at[i]));
        if (!node_have[OLD_AT(i, !at[i])]) take_node(OLD_AT(i, !at[i]));
        taken[i] = now();
        glClear(GL_COLOR_BUFFER_BIT);
    }
    return INS + OLD_AT(i, !at[i]);
}

/* Draw one node. Returns 0 when it keeps the picture it had. */
/* The video's past is wanted: by the panel's effect, or by one in a node that
 * the video goes into. */
static int past_wanted(void)
{
    int i;

    if (uses_past((int)V(P_SHAPE)) || (melted < 1.0f && uses_past(last_shape))) return 1;
    for (i = 0; i < NODES; i++) if (node_need[i] && uses_past(SHAPE_OF(N_KIND(i))) && N_A(i) == IN_VIDEO) return 1;
    return 0;
}

/* What goes into node i, for the effects that take more than its picture: in
 * small where the processor sees it, and as it was before. */
static void look_in(int i, int in)
{
    static unsigned char p[2 * TINY_H][2 * TINY_W][4];
    int shape = SHAPE_OF(N_KIND(i)), all = ON(P_FINE) ? 1 : 2, small = uses_tiny(shape), x, y, k;

    if (in == IN_VIDEO || in == IN_NONE || !node_have[in == IN_EFFECT ? NODES : in - IN_NODE]) return;
    if (!small && (!uses_past(shape) || (past_count[i] > 0 && past_due[i] < 1.9f))) return;
    x = small ? 2 * TINY_W : PAST_SIZE;
    y = small ? 2 * TINY_H : PAST_SIZE;
    if (all * win_w < x || all * win_h < y) return;     /* there is no room to draw it */
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glViewport(0, 0, x, y);
    flat_view();
    node_edge = 0.5f;
    put_in(in, 1.0f);
    if (small) {
        glReadBuffer(target);
        glReadPixels(0, 0, x, y, GL_RGBA, GL_UNSIGNED_BYTE, p);
        for (y = 0; y < TINY_H; y++)
            for (x = 0; x < TINY_W; x++)
                for (k = 0; k < 3; k++)
                    tinies[i][y][x][k] = (unsigned char)((p[2 * y][2 * x][k] + p[2 * y][2 * x + 1][k] + p[2 * y + 1][2 * x][k] + p[2 * y + 1][2 * x + 1][k] + 2) >> 2);
        tiny_from = i;
        tiny = tinies[i];
    } else {
        take_past(i);
    }
    glViewport(0, 0, win_w, win_h);
    glEnable(GL_SCISSOR_TEST);
}

static int draw_node(int i, float angle)
{
    int kind = N_KIND(i), a = N_A(i), b = N_B(i), x, y, k;
    float amount = V(P_NODE + NODE_HAS * i + 3), move = V(P_NODE + NODE_HAS * i + 4), c, col[3], s0, s1;

    if (kind == NODE_HOLD) {
        if (node_have[i] && now() - node_held[i] < amount) return 0;
        node_held[i] = now();
    }
    if (is_shape(kind)) look_in(i, a);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_BLEND);
    flat_view();
    node_edge = 0.0f;
    if (is_shape(kind)) {
        if (a != IN_VIDEO) past_from = i;
        node_feed = a != IN_VIDEO;
        node_edge = 0.5f;
        if (!node_feed || from_in(a, 1.0f, 1.0f, 1.0f)) draw_one(SHAPE_OF(kind), 1.0f, 0, angle);
        node_feed = 0;
        past_from = tiny_from = NODES;
        tiny = tinies[NODES];
        glEnable(GL_TEXTURE_2D);
        return 1;
    }
    switch (kind) {
    case NODE_MIX:
        /* Shares of the whole would be dim, as most effects are half dark, and
         * equal power burns out where bright ones lie together: halfway. */
        for (k = 0, c = 0.0f; k < NODE_INS; k++) if (through((int)SET(IN_AT(i, k))) != IN_NONE) c += V(LEVEL_AT(i, k));
        c = c < 1.0f ? 1.0f : (float)pow(c, 0.75);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        for (k = 0; k < NODE_INS; k++) {
            s0 = V(LEVEL_AT(i, k)) / c;
            if (s0 > 0.002f) put_in(through((int)SET(IN_AT(i, k))), s0);
        }
        break;
    case NODE_FADE:
        put_in(a, 1.0f - amount);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        put_in(b, amount);
        break;
    case NODE_ADD:
        put_in(a, 1.0f);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        put_in(b, amount);
        break;
    case NODE_MULTIPLY:
        put_in(b, amount);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        put_grey(1.0f - amount);
        glBlendFunc(GL_DST_COLOR, GL_ZERO);
        put_in(a, 1.0f);
        break;
    case NODE_SCREEN:
        put_in(a, 1.0f);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE_MINUS_DST_COLOR, GL_ONE);
        put_in(b, amount);
        break;
    case NODE_DIFFER:
        put_in(a, 1.0f);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE_MINUS_DST_COLOR, GL_ONE_MINUS_SRC_COLOR);
        put_in(b, amount);
        break;
    case NODE_SPLIT:
        put_in(a, 1.0f);
        put_side(b, amount, move);
        break;
    case NODE_NEGATIVE:
        put_in(a, 1.0f);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE_MINUS_DST_COLOR, GL_ONE_MINUS_SRC_COLOR);
        put_grey(amount);
        break;
    case NODE_COLOUR:
        for (k = 0; k < 3; k++) col[k] = 1.0f - amount + amount * (0.5f + 0.5f * (float)cos(2.0 * PI * (0.5f * move - k / 3.0)));
        if (from_in(a, col[0], col[1], col[2])) picture_quad(1.0f, 1.0f);
        break;
    case NODE_MOVE:             /* what lies outside is the picture again, mirrored */
        node_edge = 0.5f;
        if (!from_in(a, 1.0f, 1.0f, 1.0f)) break;
        c = (float)win_w / win_h;
        glScalef(1.0f / c, 1.0f, 1.0f);
        glRotatef(180.0f * move, 0.0f, 0.0f, 1.0f);
        s0 = (float)pow(4.0, 2.0 * amount - 1.0);
        glScalef(c * s0, s0, 1.0f);
        for (y = -4; y <= 4; y++)
            for (x = -4; x <= 4; x++)
                put_part(2.0f * x - 1.0f, 2.0f * y - 1.0f, 2.0f * x + 1.0f, 2.0f * y + 1.0f,
                         (float)(x & 1), (float)(y & 1), 1.0f - (x & 1), 1.0f - (y & 1));
        break;
    case NODE_FOLD:             /* a half beside its mirror; from the middle on, a quarter four times */
        if (!from_in(a, 1.0f, 1.0f, 1.0f)) break;
        s0 = 0.25f + 0.25f * move;
        s1 = s0 + 0.5f;
        if (amount < 0.5f) {
            put_part(-1.0f, -1.0f, 0.0f, 1.0f, s0, 0.0f, s1, 1.0f);
            put_part(0.0f, -1.0f, 1.0f, 1.0f, s1, 0.0f, s0, 1.0f);
        } else {
            c = 0.5f * (amount - 0.5f) * 2.0f;          /* which quarter: up as it goes up */
            put_part(-1.0f, 0.0f, 0.0f, 1.0f, s0, c + 0.5f, s1, c);
            put_part(0.0f, 0.0f, 1.0f, 1.0f, s1, c + 0.5f, s0, c);
            put_part(-1.0f, -1.0f, 0.0f, 0.0f, s0, c, s1, c + 0.5f);
            put_part(0.0f, -1.0f, 1.0f, 0.0f, s1, c, s0, c + 0.5f);
        }
        break;
    case NODE_FEEDBACK:
        c = (float)win_w / win_h;
        glScalef(1.0f / c, 1.0f, 1.0f);
        glRotatef(3.0f * move, 0.0f, 0.0f, 1.0f);
        glScalef(c * (1.0f + 0.06f * move), 1.0f + 0.06f * move, 1.0f);
        node_edge = 0.5f;
        put_in(IN_NODE + i, 0.98f * amount);
        node_edge = 0.0f;
        flat_view();
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE_MINUS_DST_COLOR, GL_ONE);
        put_in(a, 1.0f);
        break;
    case NODE_BLUR:
        soften(a, amount);
        break;
    case NODE_PULSE:
        put_in(a, 1.0f - amount + amount * (beat > 1.0f ? 1.0f : beat));
        break;
    case NODE_EDGES:
        find_edges(a, 1 + (int)(1.5f * (move + 1.0f) + 0.5f), 1.0f + 15.0f * amount);
        break;
    case NODE_SHARPEN:          /* the picture times how far it stands out, twice for the middle grey */
        put_round(a, 1.0f, 1 + (int)(3.0f * amount + 0.5f));
        turn_over();
        times(0.5f);
        put_in(a, 0.5f);
        harder();
        glBlendFunc(GL_DST_COLOR, GL_SRC_COLOR);
        put_in(a, 1.0f);
        break;
    case NODE_SKETCH:           /* dark lines on paper, which takes on the colours */
        find_edges(a, 2, 1.0f + 23.0f * amount);
        turn_over();
        s0 = 0.5f + 0.5f * move;
        for (k = 0; k < 2 && s0 > 0.01f; k++) {
            times(1.0f / (1.0f + s0));
            glBlendFunc(GL_DST_COLOR, GL_ONE);
            put_in(a, s0);
        }
        break;
    case NODE_RELIEF:           /* the slope of the light, one way */
        c = 1.0f + 4.0f * amount;
        x = (int)floor(c * cos(PI * move) + 0.5);
        y = (int)floor(c * sin(PI * move) + 0.5);
        put_beside(a, 1.0f, x, y);
        turn_over();
        times(0.5f);
        put_beside(a, 0.5f, -x, -y);
        stronger(2.0f * (float)pow(8.0, amount));   /* soft pictures have little of it */
        break;
    case NODE_LESS:
        k = b == IN_NONE;
        if (k) b = moment_ago(i, a, move);
        put_in(a, 1.0f);
        turn_over();
        put_in(b, k ? 1.0f : amount);
        turn_over();
        if (k) times(2.0f), times(1.0f + amount);
        break;
    case NODE_AND:
    case NODE_SAME:
        if (b == IN_NONE) b = moment_ago(i, a, move);
        put_in(a, 1.0f);
        glEnable(GL_COLOR_LOGIC_OP);
        glLogicOp(kind == NODE_AND ? GL_AND : GL_EQUIV);
        put_in(b, amount);
        glDisable(GL_COLOR_LOGIC_OP);
        break;
    default:                    /* Hold, now and then */
        put_in(a, 1.0f);
        break;
    }
    glDisable(GL_BLEND);
    return 1;
}

static void take_node(int i)
{
    if (node_tex[i] == 0) node_tex[i] = make_texture(node_w, node_h, &node_tw, &node_th);
    glReadBuffer(target);
    glBindTexture(GL_TEXTURE_2D, node_tex[i]);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, node_w, node_h);
    node_have[i] = 1;
}

static void run_nodes(float angle)
{
    int all_w = win_w, all_h = win_h, w = ON(P_FINE) ? win_w : win_w / 2, h = ON(P_FINE) ? win_h : win_h / 2, i;

    if (w != node_w || h != node_h) {
        for (i = 0; i <= 3 * NODES; i++) {
            if (node_tex[i] != 0) glDeleteTextures(1, &node_tex[i]);
            node_tex[i] = 0;
            node_have[i] = 0;
        }
        node_w = w;
        node_h = h;
    }
    for (i = 0; i < NODES; i++)
        if (past_tex[i][0] != 0 && !(node_need[i] && uses_past(SHAPE_OF(N_KIND(i))) && N_A(i) != IN_VIDEO)) {        /* 16 megabytes */
            glDeleteTextures(PAST, past_tex[i]);
            past_tex[i][0] = 0;
            past_count[i] = 0;
        }
    win_w = w;                  /* to the effects this is the output */
    win_h = h;
    have_half = 0;
    glViewport(0, 0, w, h);
    glScissor(0, 0, w, h);
    glEnable(GL_SCISSOR_TEST);
    if (node_need[NODES]) {
        glClear(GL_COLOR_BUFFER_BIT);
        draw_effect(angle);
        take_node(NODES);
        lap(LAP_EFFECT);
    }
    for (i = 0; i < node_count; i++) {
        if (draw_node(node_order[i], angle)) take_node(node_order[i]);
        lap(LAP_NODE + node_order[i]);
    }
    glDisable(GL_SCISSOR_TEST);
    win_w = all_w;
    win_h = all_h;
    glViewport(0, 0, win_w, win_h);
    glEnable(GL_TEXTURE_2D);
    check_gl("nodes");
}

static void draw_picture(float angle)
{
    int in = shown_in();

    if (in == IN_EFFECT) {
        draw_effect(angle);
        return;
    }
    flat_view();
    if (ON(P_TRAILS) || V(P_BACKDROP) > 0.0f) {         /* they show through where it is dark */
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE_MINUS_DST_COLOR, GL_ONE);
    }
    node_edge = 0.5f;
    put_in(in, 1.0f);
    glDisable(GL_BLEND);
}


/* The small one made `by` larger about cx, cy. */
static void ray_quad(float cx, float cy, float by)
{
    float s = (float)GLOW_W / glow_w, t = (float)GLOW_H / glow_h, l = cx - (1.0f + cx) * by, r = cx + (1.0f - cx) * by,
          b = cy - (1.0f + cy) * by, u = cy + (1.0f - cy) * by;

    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 0.0f); glVertex2f(l, b);
    glTexCoord2f(s, 0.0f);    glVertex2f(r, b);
    glTexCoord2f(s, t);       glVertex2f(r, u);
    glTexCoord2f(0.0f, t);    glVertex2f(l, u);
    glEnd();
}

/* Light that streams from the brightest places, away from a point that
 * wanders: 64 copies, each larger than the last, in three goes of four. */
static void make_rays(void)
{
    float cx = 0.40f * (float)sin(4.0 * PI * hue), cy = 0.30f + 0.20f * (float)cos(6.0 * PI * hue), step = 0.014f * (1.0f + 0.7f * beat), c;
    int go, i;

    glDisable(GL_BLEND);
    glBindTexture(GL_TEXTURE_2D, tex_glow);
    glColor3f(1.0f, 1.0f, 1.0f);
    glow_quad(0.0f, 0.0f);
    glEnable(GL_BLEND);
    glBlendFunc(GL_DST_COLOR, GL_ZERO);         /* only what is very bright */
    glow_quad(0.0f, 0.0f);
    take_glow(tex_rays);
    glBlendFunc(GL_ONE, GL_ONE);
    for (go = 0; go < 3; go++, step *= 4.0f) {
        glClear(GL_COLOR_BUFFER_BIT);
        for (i = 0; i < 4; i++) {
            c = 0.48f - 0.06f * i;              /* weaker as they go */
            glColor3f(c, c, c);
            ray_quad(cx, cy, 1.0f + step * i);
        }
        take_glow(tex_rays);
    }
    glBindTexture(GL_TEXTURE_2D, tex_glow);
}

static void make_glow(float angle)
{
    static float way[2][4][2] = { { { 1, 1 }, { -1, 1 }, { 1, -1 }, { -1, -1 } }, { { 1.4f, 0 }, { -1.4f, 0 }, { 0, 1.4f }, { 0, -1.4f } } };
    float far;
    int round, i;

    glViewport(0, 0, GLOW_W, GLOW_H);
    glScissor(0, 0, GLOW_W, GLOW_H);
    glEnable(GL_SCISSOR_TEST);
    glClear(GL_COLOR_BUFFER_BIT);
    rough = 1;
    draw_picture(angle);
    rough = 0;
    take_glow(tex_glow);
    flat_view();
    glEnable(GL_BLEND);
    glBlendFunc(GL_DST_COLOR, GL_ZERO);         /* by itself: the dark goes darker */
    glColor3f(1.0f, 1.0f, 1.0f);
    glow_quad(0.0f, 0.0f);
    take_glow(tex_glow);
    if (V(P_RAYS) > 0.01f) make_rays();
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glColor3f(0.25f, 0.25f, 0.25f);
    for (round = 0; round < 5 && V(P_GLOW) > 0.01f; round++) {
        far = 0.8f + round;
        glClear(GL_COLOR_BUFFER_BIT);
        for (i = 0; i < 4; i++) glow_quad(way[round & 1][i][0] * far * 2.0f / GLOW_W, way[round & 1][i][1] * far * 2.0f / GLOW_H);
        take_glow(tex_glow);
    }
    glDisable(GL_BLEND);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, win_w, win_h);
}

/* The aurora is many layers, and soft: at half the size they cost a quarter,
 * and it looks the same. */
static void make_half(float angle)
{
    int w = win_w / 2, h = win_h / 2;

    glViewport(0, 0, w, h);
    glScissor(0, 0, w, h);
    glEnable(GL_SCISSOR_TEST);
    glClear(GL_COLOR_BUFFER_BIT);
    draw_one(AURORA, 1.0f, 0, angle);
    glReadBuffer(target);
    glBindTexture(GL_TEXTURE_2D, tex_half);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, win_w, win_h);
    have_half = 1;
}

static void draw(float angle)
{
    float c;

    glDrawBuffer(target);
    glViewport(0, 0, win_w, win_h);
    glDisable(GL_BLEND);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    if (past_wanted()) keep_past();
    else past_count[NODES] = 0;        /* it would jump back to when it was last on */
    if (shown_in() != IN_EFFECT) run_nodes(angle);
    if ((V(P_GLOW) > 0.01f || V(P_RAYS) > 0.01f) && win_w >= GLOW_W && win_h >= GLOW_H) {
        make_glow(angle);
        lap(LAP_GLOW);
    }
    have_half = 0;
    if (shown_in() == IN_EFFECT && ((int)V(P_SHAPE) == AURORA || (melted < 1.0f && last_shape == AURORA))) make_half(angle);
    glClear(GL_COLOR_BUFFER_BIT);
    if (ON(P_TRAILS)) draw_trails();
    else if (V(P_BACKDROP) > 0.0f) draw_backdrop();
    draw_picture(angle);
    if (shown_in() == IN_EFFECT) lap(LAP_EFFECT);
    if (ON(P_TRAILS)) {
        glReadBuffer(target);
        glBindTexture(GL_TEXTURE_2D, tex_back);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, win_w, win_h);
    }
    /* After the trails, so that these do not feed on themselves. */
    if (V(P_GLOW) > 0.01f && win_w >= GLOW_W && win_h >= GLOW_H) {
        flat_view();
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glBindTexture(GL_TEXTURE_2D, tex_glow);
        glColor3f(V(P_GLOW), V(P_GLOW), V(P_GLOW));
        glow_quad(0.0f, 0.0f);
        glDisable(GL_BLEND);
    }
    if (V(P_RAYS) > 0.01f && win_w >= GLOW_W && win_h >= GLOW_H) {
        c = V(P_RAYS) * (0.65f + 0.35f * beat);
        flat_view();
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glBindTexture(GL_TEXTURE_2D, tex_rays);
        glColor3f(c, c, c);
        glow_quad(0.0f, 0.0f);
        glDisable(GL_BLEND);
    }
    if (V(P_FADE) > 0.0f || ON(P_BLACK)) {
        flat_view();
        glDisable(GL_TEXTURE_2D);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glColor4f(0.0f, 0.0f, 0.0f, ON(P_BLACK) ? 1.0f : V(P_FADE));
        glRectf(-1.0f, -1.0f, 1.0f, 1.0f);
    }
}

/* ---------------------------------------------------------------- patch */

/* What moves by itself, and which sliders it moves. A source that swings both
 * ways goes from -0.5 to 0.5, the others from 0 to 1. */
static float from_now[FROMS];
static float env[4], env_rise[4];       /* for every 1st, 2nd, 4th and 8th beat */
static double clock_last = 0.0, clock_heard = -10.0, clock_len = 0.5;
static long clock_count = 0;
static int clock_free = 1;      /* no beats: it goes on at the last tempo */

/* A beat, for the clock and the envelopes. */
static void clock_beat(double t)
{
    double gap = t - clock_heard;
    int k;

    /* A MIDI clock keeps the time: other beats move only the first envelope. */
    if (!midi_beat && t - midi_heard < 1.0) {
        env_rise[0] = 1.0f;
        return;
    }
    if (gap > 0.24 && gap < 2.0) clock_len += (clock_free ? 1.0 : 0.3) * (gap - clock_len);
    /* The first after a while may only put right where the clock was. */
    if (!clock_free || t - clock_last > 0.5 * clock_len) clock_count++;
    if (gap < 2.0) clock_free = 0;
    clock_last = clock_heard = t;
    for (k = 0; k < 4; k++)
        if (clock_count % (1 << k) == 0) env_rise[k] = 1.0f;
    from_now[FROM_RANDOM] = (float)drand48() - 0.5f;
}

/* Beats and parts of one since the start. */
static double clock_at(double t)
{
    double part;

    if (t - clock_heard > 2.5) clock_free = 1;
    if (clock_free && t - clock_last > 60.0) clock_last = t;
    while (clock_free && t - clock_last >= clock_len) {
        clock_last += clock_len;
        clock_count++;
    }
    part = (t - clock_last) / clock_len;
    return clock_count + (part > 0.999 ? 0.999 : part < 0.0 ? 0.0 : part);
}

/* A wave at x, whole numbers being rounds; `was` and `next` are for chance. */
static float wave_at(int kind, float x, float was, float next)
{
    switch (kind) {
    case SINE: return 0.5f * (float)sin(2.0 * PI * x);
    case TRIANGLE: return x < 0.25f ? 2.0f * x : x < 0.75f ? 1.0f - 2.0f * x : 2.0f * x - 2.0f;
    case RAMP_UP: return x - 0.5f;
    case RAMP_DOWN: return 0.5f - x;
    case SQUARE: return x < 0.5f ? 0.5f : -0.5f;
    case JUMPS: return next;
    default: return was + (next - was) * x * x * (3.0f - 2.0f * x);
    }
}

static int routed(int from)
{
    int i;

    for (i = 0; i < ROUTES; i++) if ((int)SET(P_ROUTE + 3 * i) == from) return 1;
    return 0;
}

static int sees_picture(void)
{
    return routed(FROM_LIGHT) || routed(FROM_MOTION);
}

static float mean_band(int from, int to)
{
    float v = 0.0f;
    int i;

    for (i = from; i < to; i++) v += band[i];
    return to > from ? v / (to - from) : 0.0f;
}

/* Where every source is, dt seconds on. */
static void move_sources(double t, float dt)
{
    static double turn[LFOS];           /* rounds so far */
    static long round_was[LFOS];
    static float was[LFOS], next[LFOS];
    static unsigned char before[TINY_H][TINY_W];
    double at = clock_at(t), x;
    float v, d;
    long whole;
    int i, j, k;

    for (k = 0; k < LFOS; k++) {
        v = V(P_LFO + 3 * k);
        i = (int)SET(P_LFO + 3 * k + 2);
        if (i > 0) turn[k] = at / lock_beats[i];
        else turn[k] += dt * 0.02 * pow(200.0, v);
        whole = (long)floor(turn[k]);
        if (whole != round_was[k]) {
            round_was[k] = whole;
            was[k] = next[k];
            next[k] = (float)drand48() - 0.5f;
        }
        from_now[FROM_LFO + k] = wave_at((int)SET(P_LFO + 3 * k + 1), (float)(turn[k] - whole), was[k], next[k]);
    }
    for (k = 0; k < 4; k++) {
        if (env_rise[k] > 0.0f) {
            env[k] += V(P_ATTACK) < 0.02f ? 1.0f : dt / V(P_ATTACK);
            if (env[k] >= 1.0f) env[k] = 1.0f, env_rise[k] = 0.0f;
        } else {
            env[k] *= (float)exp(-3.0 * dt / V(P_DECAY));
        }
        from_now[FROM_BEAT + k] = env[k];
    }
    i = (int)SET(P_PACE);
    x = at * (i == 0 ? 2.0 : i == 1 ? 1.0 : i == 2 ? 0.5 : 0.25);
    step_now = (int)((long)floor(x) % STEPS_LONG);
    from_now[FROM_STEPS] = V(P_STEP + step_now);
    if (routed(FROM_BASS) || routed(FROM_MIDDLE) || routed(FROM_TREBLE) || routed(FROM_LOUD)) {
        hear();
        i = bands > 0 && t - band_time < 1.0 ? bands : 0;
        from_now[FROM_BASS] = mean_band(0, (i + 3) / 4);
        from_now[FROM_MIDDLE] = mean_band(i / 4, i - i / 4);
        from_now[FROM_TREBLE] = mean_band(i - (i + 3) / 4, i);
        from_now[FROM_LOUD] = mean_band(0, i);
    }
    if (tiny_new && sees_picture()) {
        v = d = 0.0f;
        for (j = 0; j < TINY_H; j++)
            for (i = 0; i < TINY_W; i++) {
                k = (tiny[j][i][0] * 5 + tiny[j][i][1] * 9 + tiny[j][i][2] * 2) >> 4;
                v += k;
                d += k > before[j][i] ? k - before[j][i] : before[j][i] - k;
                before[j][i] = (unsigned char)k;
            }
        v /= 255.0f * TINY_W * TINY_H;
        d /= 25.0f * TINY_W * TINY_H;           /* a tenth of full scale is a lot of motion */
        if (d > 1.0f) d = 1.0f;
        from_now[FROM_LIGHT] = v;
        from_now[FROM_MOTION] = d > from_now[FROM_MOTION] ? d : 0.85f * from_now[FROM_MOTION] + 0.15f * d;
        tiny_new = 0;
    }
    for (k = 0; k < KNOBS; k++) from_now[FROM_KNOB + k] = V(P_KNOB + k);
}

/* The sliders moved, from where they are set. */
static void move_sliders(void)
{
    float off[TOS], v;
    int i, k, from;

    for (i = 0; i < TOS; i++) off[i] = 0.0f;
    for (i = 0; i < ROUTES; i++)
        if ((from = (int)SET(P_ROUTE + 3 * i)) != FROM_NONE) off[(int)SET(P_ROUTE + 3 * i + 1)] += V(P_ROUTE + 3 * i + 2) * from_now[from];
    for (i = 0; i < TOS; i++) {
        if (off[i] == 0.0f) continue;
        for (k = to_param[i]; k < P_OUT || !FOR_ALL(i); k += NODE_HAS) {
            v = V(k) + off[i] * (par[k].high - par[k].low);
            if (TURNS(k)) v = round_off(v);
            V(k) = v < par[k].low ? par[k].low : v > par[k].high ? par[k].high : v;
            if (!FOR_ALL(i)) break;
        }
    }
}

/* ---------------------------------------------------------------- MIDI */

#define MIDI_PORTS 8
#define LOW_NOTE 36             /* the first pad, and the lowest key of a five-octave keyboard */
static MDport midi_port[MIDI_PORTS];
static int midi_ports = 0;
static int midi_ticks = 0, midi_runs = 1;       /* the place in the song, 24 a beat */
static double midi_times[4];                    /* of the last beats */
static int midi_timed = 0;
static unsigned char held[128];

/* Take MIDI from the ports IRIX has now. */
static void open_midi(void)
{
    char text[80], *name;
    int i, n;

    for (i = 0; i < midi_ports; i++) mdClosePort(midi_port[i]);
    midi_ports = 0;
    memset(held, 0, sizeof held);
    from_now[FROM_HELD] = 0.0f;
    text[0] = 0;
    n = mdInit();
    for (i = 0; i < n && midi_ports < MIDI_PORTS; i++) {
        name = mdGetName(i);
        if (name == NULL || (midi_only != NULL && strcmp(name, midi_only) != 0)) continue;
        if (strcmp(name, "Software Synth") == 0) continue;      /* it only plays */
        midi_port[midi_ports] = mdOpenInPort(name);
        if (midi_port[midi_ports] == NULL) continue;
        mdSetStampMode(midi_port[midi_ports], MD_NOSTAMP);
        midi_ports++;
        if (strlen(text) + strlen(name) + 8 < sizeof text) sprintf(text + strlen(text), "%s%s", text[0] ? ", " : "Port: ", name);
    }
    midi_say(midi_ports > 0 ? text : "No MIDI port: run startmidi, then press Find MIDI");
}

/* Put the clock where the song is, in 24ths of a beat: its count goes on from
 * the start of a round of 32 beats. */
static void midi_place(double t, int ticks)
{
    clock_count = (clock_count / 32 + 1) * 32 + ticks / 24 - (ticks % 24 == 0);
    clock_last = t - ticks % 24 / 24.0 * clock_len;
    clock_heard = t;
    clock_free = 0;
    midi_ticks = ticks;
    midi_timed = 0;
}

static void midi_tick(double t)
{
    int i;

    if (!ON(P_CLOCK)) return;
    if (t - midi_heard > 1.0) midi_timed = 0;
    midi_heard = t;
    if (!midi_runs) return;
    if (midi_ticks++ % 24 != 0) return;
    midi_beat = 1;
    beat_told = t;
    kick(1.0f);
    midi_beat = 0;
    /* Clocks are seen once a picture; over four beats that evens out. */
    if (midi_timed > 0) {
        i = midi_timed < 4 ? midi_timed : 4;
        clock_len = (t - midi_times[(midi_timed - i) % 4]) / i;
        if (clock_len < 0.1) clock_len = 0.1;
    }
    midi_times[midi_timed++ % 4] = t;
    if (midi_timed >= 1000) midi_timed -= 400;
}

/* The monitor's list, the newest last. */
#define MON_LINES 20
#define MON_WIDE 80
static char mon_line[MON_LINES][MON_WIDE];
static long mon_count = 0, mon_clocks = 0;
static int mon_stale = 1;
static Widget mon_box = NULL, mon_text;

static void midi_log(int status, int a, int b)
{
    static char *key[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    char what[40], does[40], *t;
    int p, on = P_NOTES;

    if (status == MD_TIMINGCLOCK) {
        mon_clocks++;
        return;
    }
    if (status == 0xfe) return;         /* active sensing: some keyboards send it all the time */
    does[0] = 0;
    switch (status & 0xf0) {
    case MD_NOTEOFF: sprintf(what, "Note off    %3d %s%d", a, key[a % 12], a / 12 - 2); break;
    case MD_NOTEON:
        sprintf(what, "Note %s    %3d %s%d, velocity %d", b > 0 ? "on " : "off", a, key[a % 12], a / 12 - 2, b);
        p = a - LOW_NOTE;
        if (b == 0) break;
        if ((int)SET(on) == NOTES_BEAT) strcpy(does, "beat");
        if ((int)SET(on) == NOTES_PRESETS && p >= 0 && p < PRESETS) sprintf(does, "preset %d", p + 1);
        if ((int)SET(on) == NOTES_SHAPES && p >= 0 && p < SHAPES) strcpy(does, shape_name[p]);
        break;
    case MD_CONTROLCHANGE:
        sprintf(what, "Control     %3d to %d", a, b);
        if (a < CCS && cc_param[a] >= 0) sprintf(does, "%s, %s", par[cc_param[a]].group, par[cc_param[a]].label);
        else if (a == 1) strcpy(does, "mod wheel");
        break;
    case MD_PROGRAMCHANGE:
        sprintf(what, "Program     %3d", a + 1);
        if (a < PRESETS) sprintf(does, "preset %d", a + 1);
        break;
    case MD_PITCHBENDCHANGE: sprintf(what, "Pitch bend  %d", (a | b << 7) - 8192); break;
    case 0xa0: sprintf(what, "Key pressure %d to %d", a, b); break;
    case 0xd0: sprintf(what, "Pressure    %d", a); break;
    default:
        switch (status) {
        case MD_START: strcpy(what, "Start"); break;
        case MD_CONTINUE: strcpy(what, "Continue"); break;
        case MD_STOP: strcpy(what, "Stop"); break;
        case MD_SONGPOSITIONPOINTER: sprintf(what, "Song position, beat %d", (a | b << 7) / 4 + 1); break;
        case 0xf0: strcpy(what, "System exclusive"); break;
        default: sprintf(what, "System %02x", status); break;
        }
    }
    t = mon_line[mon_count % MON_LINES];
    if (status < 0xf0) {
        sprintf(t, "%6ld  ch %2d  %-34s", mon_count + 1, (status & 15) + 1, what);
        if (SET(P_CHANNEL) > 0.5f && (status & 15) + 1 != (int)SET(P_CHANNEL)) strcpy(does, "(other channel)");
    } else {
        sprintf(t, "%6ld         %-34s", mon_count + 1, what);
    }
    if (does[0]) sprintf(t + strlen(t), " %.28s", does);
    mon_count++;
    mon_stale = 1;
}

static char *write_monitor(void)
{
    static char text[(MON_LINES + 3) * (MON_WIDE + 2)];
    char *t = text;
    double t_now = now();
    long i;

    if (!ON(P_CLOCK)) t += sprintf(t, "Clock: turned off in the Modulation window (%ld clocks)", mon_clocks);
    else if (t_now - midi_heard > 1.0) t += sprintf(t, "Clock: none now (%ld so far)", mon_clocks);
    else if (!midi_runs) t += sprintf(t, "Clock: stopped at beat %d", midi_ticks / 24 + 1);
    else t += sprintf(t, "Clock: %.1f beats a minute, beat %d", 60.0 / clock_len, (midi_ticks > 0 ? midi_ticks - 1 : 0) / 24 + 1);
    t += sprintf(t, "\n\n");
    if (mon_count == 0) t += sprintf(t, "%s", midi_ports > 0 ? "Nothing has come yet." : "There is no MIDI port: run startmidi, then press Find MIDI.");
    for (i = mon_count > MON_LINES ? mon_count - MON_LINES : 0; i < mon_count; i++)
        t += sprintf(t, "%s\n", mon_line[i % MON_LINES]);
    return text;
}

/* Bring the window up to date, five times a second at most. */
static void show_monitor(void)
{
    static double shown = -1.0;
    double t = now();

    if (mon_box == NULL || !XtIsManaged(mon_box) || (t - shown < 0.2 && t >= shown)) return;
    if (!mon_stale && t - shown < 0.5) return;          /* the clock's line */
    shown = t;
    mon_stale = 0;
    XmTextSetString(mon_text, write_monitor());
}

static void on_mon_close(Widget w, XtPointer which, XtPointer call)
{
    (void)w;
    (void)which;
    (void)call;
    XtUnmanageChild(mon_box);
}

static void on_mon_clear(Widget w, XtPointer which, XtPointer call)
{
    (void)w;
    (void)which;
    (void)call;
    mon_count = mon_clocks = 0;
    mon_stale = 1;
}

static void on_monitor(Widget w, XtPointer which, XtPointer call)
{
    Arg a[8];
    Widget b;

    (void)w;
    (void)which;
    (void)call;
    if (mon_box == NULL) {
        mon_box = XmCreateFormDialog(top, "monitor", NULL, 0);
        XtVaSetValues(mon_box, XmNautoUnmanage, False, XmNhorizontalSpacing, 6, XmNverticalSpacing, 6, NULL);
        XtVaSetValues(XtParent(mon_box), XmNtitle, "o2fx MIDI monitor", XmNdeleteResponse, XmUNMAP, NULL);
        b = make(xmPushButtonWidgetClass, mon_box, "clear", "Clear");
        XtVaSetValues(b, XmNleftAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, NULL);
        XtAddCallback(b, XmNactivateCallback, on_mon_clear, NULL);
        b = make(xmPushButtonWidgetClass, mon_box, "close", "Close");
        XtVaSetValues(b, XmNrightAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, NULL);
        XtAddCallback(b, XmNactivateCallback, on_mon_close, NULL);
        XtSetArg(a[0], XmNeditMode, XmMULTI_LINE_EDIT);
        XtSetArg(a[1], XmNeditable, False);
        XtSetArg(a[2], XmNcursorPositionVisible, False);
        XtSetArg(a[3], XmNrows, MON_LINES + 3);
        XtSetArg(a[4], XmNcolumns, MON_WIDE);
        mon_text = XmCreateText(mon_box, "helptext", a, 5);
        XtVaSetValues(mon_text, XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM,
                      XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, b, NULL);
        XtManageChild(mon_text);
    }
    mon_stale = 1;
    XtManageChild(mon_box);
    XMapRaised(dpy, XtWindow(XtParent(mon_box)));
}

/* Set a control from 0 to 127, with 64 in the middle. */
static void midi_set(int p, int v)
{
    float x = v <= 64 ? v / 128.0f : 0.5f + (v - 64) / 126.0f;

    set_param(p, par[p].low + (par[p].high - par[p].low) * x);
    osc_send(p);
}

static float knob_at[CCS], knob_set[CCS];       /* where a knob is, and what it last set; both from 0 to 1 */
static int knob_known[CCS];

/* Whether the knob holds its slider, or has just come to where that is. */
static int picks_up(int cc, int p, int v)
{
    float x = v <= 64 ? v / 128.0f : 0.5f + (v - 64) / 126.0f, at = (SET(p) - par[p].low) / (par[p].high - par[p].low), was = knob_at[cc];
    int knew = knob_known[cc];
    char text[120];

    knob_at[cc] = x;
    knob_known[cc] = 1;
    if (par[p].kind != SLIDER || !ON(P_PICKUP) || (knew && fabs(knob_set[cc] - at) < 0.0001) || fabs(x - at) < 0.03 ||
        (knew && (was - at) * (x - at) <= 0.0f)) {
        knob_set[cc] = x;
        return 1;
    }
    knob_set[cc] = -1.0f;
    sprintf(text, "%s waits for its knob: turn it %s", par[p].label, x < at ? "up" : "down");
    say(text);
    return 0;
}

static void midi_control(int cc, int v)
{
    char text[80];
    int i, learned = learning && learn_param >= 0;

    if (cc >= CCS) {
        /* All sound off, all notes off and what follows. */
        if (cc == 120 || cc >= 123) memset(held, 0, sizeof held);
        return;
    }
    if (learning && learn_param >= 0) {
        for (i = 0; i < CCS; i++) if (cc_param[i] == learn_param) cc_param[i] = -1;
        cc_param[cc] = learn_param;
        sprintf(text, "MIDI control %d moves %s, %s", cc, par[learn_param].group, par[learn_param].label);
        midi_say(text);
        strcpy(board_told, text);       /* the nodes window says it too */
        board_says = board_told;
        board_stale = 1;
        learn_param = -1;
        save_presets();
        knob_at[cc] = knob_set[cc] = v <= 64 ? v / 128.0f : 0.5f + (v - 64) / 126.0f;
        knob_known[cc] = 1;
    }
    if (cc == 1) from_now[FROM_WHEEL] = v / 127.0f;
    if (cc_param[cc] >= 0 && (learned || picks_up(cc, cc_param[cc], v))) midi_set(cc_param[cc], v);
}

static void midi_note(int note, int velocity)
{
    float x = (note - LOW_NOTE) / 60.0f;
    int i = note - LOW_NOTE;

    held[note] = (unsigned char)(velocity > 0);
    if (velocity == 0) return;
    from_now[FROM_NOTE] = x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x;
    from_now[FROM_VELOCITY] = velocity / 127.0f;
    switch ((int)SET(P_NOTES)) {
    case NOTES_BEAT:
        beat_told = now();
        kick(velocity / 127.0f);
        break;
    case NOTES_PRESETS:
        recall_preset(i);
        break;
    case NOTES_SHAPES:
        if (i < 0 || i >= SHAPES) break;
        set_param(P_SHAPE, (float)i);
        osc_send(P_SHAPE);
        break;
    }
}

static void midi_message(int status, int a, int b)
{
    int i;

    midi_log(status, a, b);
    switch (status) {
    case MD_TIMINGCLOCK: midi_tick(now()); return;
    case MD_START: midi_runs = 1; if (ON(P_CLOCK)) midi_place(now(), 0); return;
    case MD_CONTINUE: midi_runs = 1; if (ON(P_CLOCK)) midi_place(now(), midi_ticks); return;
    case MD_STOP: midi_runs = 0; return;
    case MD_SONGPOSITIONPOINTER: if (ON(P_CLOCK)) midi_place(now(), (a | b << 7) * 6); return;
    }
    if (status < 0x80 || status >= 0xf0) return;
    if (SET(P_CHANNEL) > 0.5f && (status & 15) + 1 != (int)SET(P_CHANNEL)) return;
    switch (status & 0xf0) {
    case MD_NOTEOFF: midi_note(a, 0); break;
    case MD_NOTEON: midi_note(a, b); break;
    case MD_CONTROLCHANGE: midi_control(a, b); break;
    case MD_PROGRAMCHANGE: recall_preset(a); break;
    case MD_PITCHBENDCHANGE:
        i = (a | b << 7) - 8192;
        from_now[FROM_BEND] = i / 16384.0f;
        break;
    }
    from_now[FROM_HELD] = 0.0f;
    for (i = 0; i < 128; i++) if (held[i]) from_now[FROM_HELD] = 1.0f;
}

static void read_midi(void)
{
    struct timeval none;
    MDevent e;
    fd_set r;
    int i, n, fd;

    for (i = 0; i < midi_ports; i++) {
        fd = mdGetFd(midi_port[i]);
        for (n = 0; n < 500; n++) {
            FD_ZERO(&r);
            FD_SET(fd, &r);
            none.tv_sec = none.tv_usec = 0;
            if (select(fd + 1, &r, NULL, NULL, &none) <= 0) break;
            e.sysexmsg = NULL;
            if (mdReceive(midi_port[i], &e, 1) < 1) {
                mdClosePort(midi_port[i]);
                midi_port[i--] = midi_port[--midi_ports];
                midi_say("A MIDI port is gone: press Find MIDI when it is back");
                break;
            }
            if ((e.msg[0] & 0xff) == 0xf0) {
                midi_log(0xf0, 0, 0);
                if (e.sysexmsg != NULL) mdFree(e.sysexmsg);
            } else {
                midi_message(e.msg[0] & 0xff, e.msg[1] & 0x7f, e.msg[2] & 0x7f);
            }
        }
    }
}

/* The wheels in a flight through the streets, 15 times a second at most. */
static void roll_wheels(double angle)
{
    static double at = 0.0, shown = 0.0;
    static float faced = 0.0f;
    int on = in_use(CITY) && ON(P_STREETS);
    float way = on ? look_at((float)(angle * 0.024)) * 180.0f / (float)PI : 0.0f, gone = (float)((angle - at) * 0.024);

    at = angle;
    if (view_shell == NULL) return;
    if (on != flying) {
        /* Dolly has two ends, but a flight has none. */
        flying = on;
        wheel_held = -1;
        rolled[0] = rolled[1] = rolled[2] = 0.0f;
        wheel_at[2] = (int)floor(100.0f * SET(P_DOLLY) + 0.5f);
        XtVaSetValues(par[P_DOLLY].w, XmNminimum, on ? 0 : -100, XmNmaximum, on ? 0 : 100, SgNangleRange, on ? 0 : 300, XmNvalue, wheel_at[2], NULL);
        par[P_ROTY].stale = par[P_DOLLY].stale = 1;
    } else if (on) {
        if (wheel_held != P_ROTY) rolled[1] = (float)fmod(rolled[1] + 10.0f * (way - faced), 3600.0);
        if (wheel_held != P_DOLLY && fabs(gone) < 10.0f) rolled[2] = (float)fmod(rolled[2] + ONCE_ROUND / 6 * gone, ONCE_ROUND);
        if (now() - shown > 1.0 / 15.0 && (gone != 0.0f || way != faced)) {
            shown = now();
            par[P_ROTY].stale = par[P_DOLLY].stale = 1;
        }
    }
    faced = way;
}

/* Bring what the picture is drawn with dt seconds nearer to what is set. */
/* Let go of in full swing, it goes on turning until something else sets it. */
static void spin_view(float dt)
{
    if (spin_x == 0.0f && spin_y == 0.0f) return;
    if (SET(P_ROTX) != spun_x || SET(P_ROTY) != spun_y) {
        spin_x = spin_y = 0.0f;
        return;
    }
    set_param(P_ROTX, spun_x = round_off(spun_x + spin_x * dt));
    set_param(P_ROTY, spun_y = round_off(spun_y + spin_y * dt));
}

static void glide(float dt)
{
    float over = SET(P_GLIDE), part, turn;
    int i, k;

    if (over < 1.5f && now() - auto_melt < 1.6) over = 1.5f;
    part = over < 0.05f ? 1.0f : 1.0f - (float)exp(-4.0f * dt / over);

    move_sources(now(), dt);        /* with rates as the last picture left them */
    for (i = 0; i < PARAMS; i++) {
        if (par[i].kind != SLIDER) continue;
        if (TURNS(i)) par[i].at = SET(i) - round_off(SET(i) - par[i].at);
        par[i].at += (SET(i) - par[i].at) * part;
        if (fabs(SET(i) - par[i].at) < 0.001 * (par[i].high - par[i].low)) par[i].at = SET(i);
        V(i) = TURNS(i) ? round_off(par[i].at) : par[i].at;
    }
    move_sliders();
    if (SET(P_SHAPE) != V(P_SHAPE)) {
        last_shape = (int)V(P_SHAPE);
        V(P_SHAPE) = SET(P_SHAPE);
        melted = 0.0f;
        if ((int)V(P_SHAPE) == TITLES) title_time = now();
    }
    melted = over < 0.05f ? 1.0f : melted + dt / over;
    if (melted > 1.0f) melted = 1.0f;
    /* The colours go round once a minute. */
    hue = (float)fmod(hue + dt / 60.0, 1.0);
    for (k = 0; k < 3; k++) {
        turn = 0.60f + 0.40f * (float)cos(2.0 * PI * (hue - k / 3.0));
        V(P_RED + k) *= 1.0f - V(P_HUE) + V(P_HUE) * turn;
    }
}

/* ------------------------------------------------------------ main loop */

static void handle_x(void)
{
    XtInputMask m;
    XEvent e;

    while ((m = XtAppPending(app)) != 0 && !quit) {
        if (!(m & XtIMXEvent)) {
            XtAppProcessEvent(app, m);
            continue;
        }
        XtAppNextEvent(app, &e);
        if (e.xany.window != win) {
            if (asks(&e) || to_start(&e) || ((e.type == KeyPress || e.type == KeyRelease) && hot_key(&e, 1))) continue;
            XtDispatchEvent(&e);
        } else if (e.type == ConfigureNotify) {
            if (e.xconfigure.width != win_w || e.xconfigure.height != win_h) {
                win_w = e.xconfigure.width > MAX_WIN ? MAX_WIN : e.xconfigure.width;
                win_h = e.xconfigure.height > MAX_WIN ? MAX_WIN : e.xconfigure.height;
                if (hidden && !size_hidden()) die("no pbuffer of that size: try -W");
                size_output();
            }
        } else if (view_held || (e.type == ButtonPress && e.xbutton.button != Button3 && view_used() && XmToggleButtonGetState(hand_button))) {
            hold_view(&e);
        } else if (e.type == ButtonPress) {
            poke((float)e.xbutton.x / win_w, 1.0f - (float)e.xbutton.y / win_h, 1.0f);
        } else if (e.type == MotionNotify) {
            poke((float)e.xmotion.x / win_w, 1.0f - (float)e.xmotion.y / win_h, 0.3f);
        } else if (e.type == KeyPress || e.type == KeyRelease) {
            hot_key(&e, 0);
        }
    }
}

/* Everything that moves goes on to time t; then the picture. */
static void put_picture(double t)
{
    int i;
    static double last = 0.0, angle = 0.0, steps = 0.0;
    static float rush = 0.0f;
    double dt = last == 0.0 || t - last > 0.5 ? 1.0 / 60.0 : t - last;

    last = t;
    /* The beat of the sound, unless somebody else gives it. */
    if (ON(P_LISTEN)) ear_take();
    if (beat_heard > 0.0f && ON(P_LISTEN) && t - beat_told > 4.0) kick(beat_heard);
    beat_heard = 0.0f;
    autopilot(t, dt);
    spin_view((float)dt);
    glide((float)dt);
    plan_nodes();
    if (hd && hd_late && field[HD].have && !none_shown()) upload(hd_pixels, HD_W, HD_H, &field[HD]);
    /* A beat is a jolt, but in the wormhole a surge. */
    rush += (beat - rush) * (1.0f - (float)exp(-7.0 * dt));
    angle = fmod(angle + V(P_SPEED) * dt * (1.0 + ((int)V(P_SHAPE) == WORMHOLE ? 2.0 * rush : 3.0 * beat)), 36000000.0);
    roll_wheels(angle);
    beat *= (float)exp(-5.0 * dt);
    move_rings((float)dt);
    if (beat < 0.01f) beat = 0.0f;
    for (i = 0; i <= NODES; i++) past_due[i] += (float)(dt * 60.0);
    for (steps += dt * 60.0; steps >= 1.0; steps -= 1.0) {
        if (in_use(RUBBER)) move_rubber();
        if (in_use(PARTICLES)) move_parts();
        if (in_use(POLY)) move_poly();
        if (in_use(MORPH)) move_morph();
        if (in_use(SHATTER)) move_glass();
        if (in_use(WORMHOLE)) move_hole();
    }
    lap(LAP_MOVE);
    draw((float)angle);
    lap(LAP_FINISH);
    if (hidden) {
        show_hidden();
        show_window();
    } else {
        glXSwapBuffers(dpy, win);
    }
    lap(LAP_WINDOW);
}

/* The HD input on or off, as its switch says. The board rests meanwhile. */
static void choose_input(void)
{
    DMbuffer b[2];
    int k;

    if (ON(P_HD) == hd) return;
    if (!hd) {
        hd_number = 0;
        hd_wrong = NULL;
        if (hd_newest() < 0) {
            set_param(P_HD, 0.0f);
            osc_send(P_HD);
            return;
        }
        field[HD].have = 0;
        vlEndTransfer(svr, path);
        newest_pictures(b);
        for (k = 0; k < 2; k++)
            if (b[k] != NULL) dmBufferFree(b[k]);
        hd = 1;
    } else {
        hd = 0;
        if (vlBeginTransfer(svr, path, 0, NULL) < 0) die_vl("vlBeginTransfer");
    }
}

/* The preview shown or hidden. Without Syphon it is the only output, and
 * stays. */
static void choose_window(void)
{
    static int was = 1;
    int is = ON(P_SHOWN) || !hidden || out_error != 0;

    if (is == was) return;
    was = is;
    if (is) XMapRaised(dpy, XtWindow(view_shell));
    else XWithdrawWindow(dpy, XtWindow(view_shell), DefaultScreen(dpy));
}

/* The output in HD or as it was, as its switch says. The switch follows a
 * window that is resized by hand, too. */
static void choose_output(void)
{
    static int was = 0, w = 640, h = 480;
    static double asked = -10.0;
    int is = win_w == HD_W && win_h == HD_H;

    if (ON(P_HD_OUT) != was) {
        was = !was;
        if (was && !is) {
            w = win_w;
            h = win_h;
            size_view(HD_W, HD_H);
        } else if (!was && is) {
            size_view(w, h);
        }
        asked = now();
    } else if (is != was && now() - asked > 2.0) {
        was = is;
        set_param(P_HD_OUT, (float)is);
        osc_send(P_HD_OUT);
    }
}

static void run(void)
{
    DMbuffer b[2];
    struct timeval tv;
    fd_set r;
    char text[160], from[32];
    double t, since, taken = 0.0, since_last, came_at = now(), drawn_at = 0.0;
    int vfd, xfd = ConnectionNumber(dpy), top_fd, drawn = 0, came, count = 0, hold, shown = 0, k, n, frames = 0, first = 1, arrived = 0, lost;

    if (vlPathGetFD(svr, path, &vfd) < 0) die_vl("vlPathGetFD");
    if (vlBeginTransfer(svr, path, 0, NULL) < 0) die_vl("vlBeginTransfer");
    since = now();
    while (!quit) {
        handle_x();
        read_osc();
        read_midi();
        show_monitor();
        choose_input();
        choose_output();
        choose_window();
        show_values();
        tips(now());
        tell_syphon(0);
        ear_rest();
        t = now();
        save_last(t, 0);
        if (t - since >= 1.0) {
            from[0] = 0;
            if (hd) sprintf(from, " (HD: %.0f new)", frames / (t - since));
            if (hd_wrong != NULL) strcpy(text, hd_wrong);
            else if (ON(P_BLACK)) strcpy(text, "BLACKOUT is on. B or the Blackout switch ends it");
            else if (!hd && arrived == 0) strcpy(text, drawn > 0 ? "No video is arriving: the effects go on with the last picture" : "No video is arriving");
            else if (hidden && out_error != 0) sprintf(text, "%.0f fps.  Not in Syphon: error %d. Try -W", drawn / (t - since), out_error);
            else if (osc_fd < 0) sprintf(text, "%.0f fps%s.  No OSC: port %d is taken", drawn / (t - since), from, listen_port);
            else sprintf(text, "Version %d.  %.0f fps%s.  OSC in %d, out %s:%d", VERSION, drawn / (t - since), from,
                         listen_port, inet_ntoa(osc_to.sin_addr), (int)ntohs(osc_to.sin_port));
            if (t >= input_until) set_status(text);
            drawn = frames = arrived = 0;
            since = t;
        }
        hold = (int)(V(P_STUTTER) + 0.5f);
        lap(LAP_REST);
        if (hd) {
            /* Whether or not there is a new one, what is done to it goes on,
             * but no faster than the screen. */
            if ((n = hd_newest()) < 0) {
                set_param(P_HD, 0.0f);
                osc_send(P_HD);
                continue;
            }
            if (n != 0 && n != hd_number && (!field[HD].have || (!ON(P_FREEZE) && t - taken >= (hold - 1) / 60.0)) && hd_take(n)) {
                upload(hd_pixels, HD_W, HD_H, &field[HD]);
                frames++;
                taken = t;
            }
            lap(LAP_INPUT);
            put_picture(now());
            if (first) check_gl("drawing");
            first = 0;
            if ((since_last = now() - t) < 1.0 / 60.0) {
                tv.tv_sec = 0;
                tv.tv_usec = (long)((1.0 / 60.0 - since_last) * 1e6);
                select(0, NULL, NULL, NULL, &tv);
            }
            drawn++;
            continue;
        }
        if ((came = newest_pictures(b)) != 0) {
            came_at = t;
            arrived += came;
            /* Freeze and stutter keep the picture; what is done to it goes on.
             * Stutter lets two through, one of each kind. */
            if (hold < 2) hold = 1;
            count = (count + came) % hold;
            for (k = 0; k < 2; k++) {
                if (b[k] == NULL) continue;
                if (field[k].have && (ON(P_FREEZE) || count >= 2 || (k != newest && !ON(P_SMOOTH)))) dmBufferFree(b[k]);
                else upload_field(b[k], &field[k]);
            }
            if (ON(P_FREEZE) || count >= 2) newest = shown;
            shown = newest;
            put_picture(now());
            if (first) check_gl("drawing");
            first = 0;
            drawn++;
            continue;
        }
        /* With the video gone, the effects go on with its last picture. */
        lost = t - came_at > 0.25 && (field[0].have || field[1].have);
        if (lost && t - drawn_at >= 1.0 / 30.0) {
            put_picture(now());
            drawn_at = t;
            drawn++;
        }
        XFlush(dpy);
        FD_ZERO(&r);
        FD_SET(vfd, &r);
        FD_SET(xfd, &r);
        top_fd = vfd > xfd ? vfd : xfd;
        if (osc_fd >= 0) {
            FD_SET(osc_fd, &r);
            if (osc_fd > top_fd) top_fd = osc_fd;
        }
        tv.tv_sec = 0;
        tv.tv_usec = lost ? 5000 : 50000;       /* the panel has timers of its own */
        select(top_fd + 1, &r, NULL, NULL, &tv);
    }
}

static void usage(void)
{
    fprintf(stderr, "usage: o2fx [-N] [-H] [-l port] [-o host:port] [-n node] [-s WxH] [-m port] [-i input] [-S] [-T] [-W]\n");
    exit(2);
}

int main(int argc, char **argv)
{
    char *to = "192.168.0.1:9001";
    int c, i, fresh = 0;

    for (i = 0; i < PARAMS; i++) SET(i) = par[i].start;
    load_presets();
    while ((c = getopt(argc, argv, "NHl:o:n:s:m:i:STW")) != -1) if (c == 'N') fresh = 1;
    optind = 1;
    if (!fresh) load_last();
    if (ON(P_HD_OUT)) {
        win_w = HD_W;
        win_h = HD_H;
    }
    while ((c = getopt(argc, argv, "NHl:o:n:s:m:i:STW")) != -1) {
        switch (c) {
        case 'N': break;        /* not as it was left */
        case 'H':               /* both in HD */
            win_w = HD_W;
            win_h = HD_H;
            SET(P_HD) = SET(P_HD_OUT) = 1.0f;
            break;
        case 'l': listen_port = atoi(optarg); if (listen_port < 1 || listen_port > 65535) usage(); break;
        case 'o': to = optarg; break;
        case 'i': ear_name = optarg; break;
        case 'n': node = atoi(optarg); break;
        case 's':
            if (sscanf(optarg, "%dx%d", &win_w, &win_h) != 2 || win_w < 64 || win_h < 64 || win_w > MAX_WIN || win_h > MAX_WIN)
                usage();
            SET(P_HD_OUT) = win_w == HD_W && win_h == HD_H;
            break;
        case 'm': midi_only = optarg; break;
        case 'S': syphon = 0; break;
        case 'T': timing = 1; break;
        case 'W': by_window = 1; break;
        default: usage();
        }
    }
    for (i = 0; i < PARAMS; i++) par[i].at = V(i) = SET(i);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGHUP, on_signal);

    argc = 1;                   /* Xt would take -n for -name */
    open_panel(&argc, argv);
    open_osc(to);
    open_midi();
    open_output();
    open_video();
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    for (i = 0; i < 2; i++) field[i].tex = make_texture(vid_w, vid_h, &field[i].tex_w, &field[i].tex_h);
    field[HD].tex = make_texture(HD_W, HD_H, &field[HD].tex_w, &field[HD].tex_h);
    tex_glow = make_texture(GLOW_W, GLOW_H, &glow_w, &glow_h);
    tex_rays = make_texture(GLOW_W, GLOW_H, &glow_w, &glow_h);
    open_hidden();
    size_output();
    run();
    save_last(now(), 1);
    if (hidden) iris_call(HD_CALL, OUT_SHOW, 0, 0, 0, 0);
    tell_syphon(1);
    close_video();
    return 0;
}
