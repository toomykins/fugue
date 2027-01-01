// C interface over a one-player BYOND server, made of Within's wire layer: what the game window joins.
//
// The caller says what the player's world looks like now; bs_flush sends the difference to what the BYOND client was
// told. One thread at a time. No call throws. Looks and atoms are named by the caller's own ids.
#pragma once
#include <stdint.h>

#if defined(_WIN32)
#define BS_API __declspec(dllexport)
#else
#define BS_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define BS_ABI_VERSION 9
#define BS_NO_ICON 0xffffffffu

typedef struct bs_server bs_server;

typedef struct {
    int32_t max_x, max_y, view_w, view_h, icon_size;
    float tick_ms;
    const char* name;
    const char* dmf;  // the interface; "" = BYOND's default one
} bs_world;
// One of an atom's filters. What its type has no use for is not read.
typedef struct {
    int32_t type;   // BYOND's number: 1 blur, 2 outline, 3 drop_shadow, 4 motion_blur, 5 wave, 6 ripple, 7 alpha,
                    // 8 displace, 9 color, 10 radial_blur, 11 angular_blur, 13 layer, 14 bloom
    uint32_t icon;  // a resource, 0xffffffff = none
    const char* render_source;
    float size, x, y, offset, repeat, falloff;  // offset: a ripple's radius
    uint32_t flags;                             // or a color filter's space
    uint32_t rgba;                              // or a bloom's threshold and alpha
    float matrix[20];                           // of color and layer
    int32_t blend;
} bs_filter;
typedef struct {
    uint32_t icon;         // from bs_resource
    int32_t icon_missing;  // it has one that the caller has yet to get: bs_wanted will name this look
    const char *name, *icon_state, *maptext, *render_source, *render_target;
    int32_t dir, inherits_dir;  // inherits_dir: as an overlay, it faces its owner's dir
    int32_t pixel_x, pixel_y, pixel_w, pixel_z;
    int32_t plane, blend, invisibility, opaque, mouse_opacity;
    int32_t maptext_w, maptext_h, maptext_x, maptext_y;
    uint32_t flags;  // DM appearance_flags
    uint32_t rgba;   // r in the low byte
    float layer, glide_size;
    float transform[6];  // DM's order: a, b, c, d, e, f
    int32_t has_color_matrix;
    float color_matrix[20];
    const uint32_t *overlays, *underlays;  // looks, which may be defined later
    int32_t overlay_count, underlay_count;
    const uint32_t* verbs;  // of the atom that wears it: ids, which bs_set_verb may define later
    int32_t verb_count;
    const uint32_t* vis;  // atoms it shows as part of itself, wherever they are
    int32_t vis_count;
    int32_t vis_flags;  // DM's
    int32_t override;   // as an image, it is drawn instead of its target
    const bs_filter* filters;
    int32_t filter_count;
    const int32_t* vis_turfs;  // x, y, z of each turf it shows as part of itself, with what stands there, after vis
    int32_t vis_turf_count;
} bs_look;
// DM's `set src`: one of these, with `range` for the first four, and src_is when it reads `=` instead of `in`.
enum {
    BS_SRC_USR = 0,
    BS_SRC_VIEW = 1,
    BS_SRC_OVIEW = 2,
    BS_SRC_RANGE = 5,
    BS_SRC_ORANGE = 6,
    BS_SRC_USR_LOC = 3,
    BS_SRC_USR_CONTENTS = 8,
    BS_SRC_WORLD = 0x10
};
typedef struct {
    const char *name, *category;
    int32_t hidden, no_popup, src, src_is, range;
    const uint32_t* arg_types;  // per argument, BYOND's input mask: 1 mob, 2 obj, 4 text, 8 num, 0x20 turf, 0x80 null,
                                // 0x100 area, 0x800 message, 0x20000 color, 0x10 file, 0x200 icon,
                                // 0x400 sound
    int32_t arg_count;
} bs_verb;
// With the types of an argument: the player picks it from a list of the caller's, which BS_CHOICES asks for.
#define BS_ARG_LISTED 0x80000000u
enum {
    BS_JOINED = 1,    // text: the player's key
    BS_LEFT = 2,      // text: why. The player may join again
    BS_MOVE = 3,      // dir
    BS_CLICK = 4,     // over, and x, y or atom; text: DM's params
    BS_VERB = 5,      // id; over, x, y and atom name its src; args
    BS_ANSWER = 6,    // id; args: the one answer, BS_ARG_NULL when it was cancelled
    BS_TOPIC = 7,     // text: what follows byond://? in a link
    BS_STAT = 8,      // the player picked a tab of the info panel; text: its name, "" for one of verbs
    BS_MEASURED = 9,  // id; x, y: the size bs_measure asked for
    // The mouse. All have DM's params in text, and what it is on in over, x, y and atom.
    BS_PRESS = 10,  // a button goes down. A BS_CLICK or BS_DROP follows
    BS_DRAG = 11,   // what was pressed is over args[0] now
    BS_DROP = 12,   // and let go of there
    BS_HOVER = 13,  // it moved, on or onto what bs_set_hover names, or off it to something else
    BS_WHEEL = 14,  // args: how far it turned to the right and up, 120 a notch
    // What may the argument after args of verb id be, with the src that over, x, y and atom name? dir is the question's
    // number, over 0, for bs_choices.
    BS_CHOICES = 15,
};
enum {
    BS_ARG_NULL = 0,
    BS_ARG_TEXT = 1,
    BS_ARG_NUM = 2,
    BS_ARG_REF = 3,
    BS_ARG_FILE = 4,
    BS_ARG_CHOICE = 5
};  // text: a name of bs_choices, and file its question; or as the player typed it, and 0
typedef struct {
    int32_t kind;
    const char* text;
    float num;
    int32_t over, x, y;   // BS_ARG_REF
    uint32_t atom;        // text: where a drag is over it, the map it is on
    uint32_t file, size;  // BS_ARG_FILE: bs_file has what is in it; text: its name
} bs_arg;
enum {
    BS_OVER_TURF = 0,
    BS_OVER_ATOM = 1,
    BS_OVER_SELF = 2,
    BS_OVER_CLIENT = 3,
    BS_OVER_STAT = 4,
    BS_OVER_IMAGE = 5,
    BS_OVER_NOTHING = 6
};
typedef struct {
    int32_t kind, dir, over, x, y;
    uint32_t atom, id;
    const char* text;  // this and args are valid until the next bs_poll
    const bs_arg* args;
    int32_t arg_count;
} bs_event;
typedef struct {
    const char *name, *value;
    uint32_t ref;  // not 0: a click on the row is a BS_CLICK over BS_OVER_STAT with this as its id
} bs_stat_row;

BS_API int32_t bs_abi_version(void);
// Listens on 127.0.0.1. port 0 = any that is free. NULL on failure, with the reason in err. The files the player may ask
// for are kept in the folder store, by content, and not in memory.
BS_API bs_server* bs_open(uint16_t port, const char* store, char* err, int32_t err_cap);
BS_API void bs_close(bs_server*);
BS_API uint16_t bs_port(bs_server*);
// 1 and the next event, or 0. Also does what is due, so call it until it returns 0, many times a second.
BS_API int32_t bs_poll(bs_server*, bs_event* out);
// Ends the player's connection.
BS_API void bs_kick(bs_server*);

BS_API void bs_set_world(bs_server*, const bs_world*);
// Adds a file. Returns its BYOND resource id. The same bytes may be added again.
BS_API uint32_t bs_resource(bs_server*, const char* name, const uint8_t* data, int32_t length);
// The largest file the player may give, for an argument or a question that asks for one. 0, as at first: none.
BS_API void bs_take_files(bs_server*, uint32_t largest);
// What is in a file, by its BYOND resource id. Valid until the next call. NULL when there is no such file.
BS_API const uint8_t* bs_file(bs_server*, uint32_t id, uint32_t* length);
// Defines a look, or changes it: everything that wears it follows.
BS_API void bs_set_look(bs_server*, uint32_t id, const bs_look*);
// Whether the world asks for BS_HOVER when the mouse enters or leaves what wears a look (over), and for each move on it
// (move). Say so before bs_set_look; it holds until the look is dropped.
BS_API void bs_set_hover(bs_server*, uint32_t look, int32_t over, int32_t move);
// A turf is shown when it is in view, or in the vis_turfs of something shown.
BS_API void bs_set_turf(bs_server*, int32_t x, int32_t y, int32_t z, uint32_t look);
// x 0 = not on the map: the player sees it only as part of what holds it in its vis.
BS_API void bs_set_atom(bs_server*, uint32_t atom, int32_t x, int32_t y, int32_t z, uint32_t look);
BS_API void bs_drop_atom(bs_server*, uint32_t atom);
// The player's body, whose verbs and sight they have wherever they look from. atom: as another's vis names it. z 0 = it does
// not stand on the map: it is in something, or nowhere.
BS_API void bs_set_self(bs_server*, uint32_t atom, int32_t x, int32_t y, int32_t z, uint32_t look, uint32_t sight,
                        int32_t see_invisible);
// Where the player looks from; until the first call that is where the body stands. atom: what stands there, 0 = the body.
// over: BS_OVER_SELF when that is what the body is in, BS_OVER_ATOM when the world chose it. z 0 = nowhere: the picture stays
// as it is.
BS_API void bs_set_eye(bs_server*, int32_t over, uint32_t atom, int32_t x, int32_t y, int32_t z);
// Forgets a look that nothing will wear any more.
BS_API void bs_drop_look(bs_server*, uint32_t id);
// Puts an atom on the player's screen, or changes it there. In client.screen order.
BS_API void bs_set_screen(bs_server*, uint32_t atom, uint32_t look, const char* screen_loc);
BS_API void bs_drop_screen(bs_server*, uint32_t atom);
// Puts an atom in the player's contents, or changes it there: verbs with `set src in usr` need it. It may be on the screen too.
BS_API void bs_set_carried(bs_server*, uint32_t atom, uint32_t look);
BS_API void bs_drop_carried(bs_server*, uint32_t atom);
// One of client.images, on a turf (x, y, z), an atom or the player (over).
BS_API void bs_set_image(bs_server*, uint32_t image, int32_t over, uint32_t atom, int32_t x, int32_t y, int32_t z,
                         uint32_t look);
BS_API void bs_drop_image(bs_server*, uint32_t image);
// Ids are under 65536.
BS_API void bs_set_verb(bs_server*, uint32_t id, const bs_verb*);
BS_API void bs_choices(bs_server*, int32_t question, const char* const* names, int32_t count);
BS_API void bs_set_client_verbs(bs_server*, const uint32_t* ids, int32_t count);
// What the info panel shows: its tabs, and the rows of the selected one. selected -1 = the player looks at a tab of verbs.
BS_API void bs_set_stat(bs_server*, const char* const* tabs, int32_t tab_count, int32_t selected,
                        const bs_stat_row* rows, int32_t row_count);
// animate(): a step from one look to another, of an atom, a turf, the player or an image (over; id = the atom or image).
// The look it ends with must be set as well. easing and flags are DM's; loop under 0 = for ever. chain: it follows the
// step before it.
typedef struct {
    int32_t over, x, y, z;
    uint32_t id, from, to;
    float ms, delay_ms;
    int32_t loop, easing, flags, chain;
} bs_step;
BS_API void bs_animate(bs_server*, const bs_step*);
// flick(): plays a state of an icon (from bs_resource) once on an atom, a turf or the player.
BS_API void bs_flick(bs_server*, int32_t over, uint32_t atom, int32_t x, int32_t y, int32_t z, uint32_t icon,
                     const char* icon_state);
// Sends what changed. The first one after BS_JOINED lets the player in, so describe the world and the player first.
BS_API void bs_flush(bs_server*);
// Looks the player should see but whose icon is missing, each named once. Returns how many; call again while it is cap.
BS_API int32_t bs_wanted(bs_server*, uint32_t* looks, int32_t cap);
// The rest go out at once, or as soon as the player is in.
BS_API void bs_text(bs_server*, const char* text);
BS_API void bs_output(bs_server*, const char* control, const char* value);
BS_API void bs_link(bs_server*, const char* url);
// resource BS_NO_ICON = stop. channel 0 = any that is free, or all to stop. volume 0..100.
BS_API void bs_sound(bs_server*, uint32_t resource, int32_t channel, int32_t repeat, float volume);
// options as browse() takes them. html NULL closes the window.
BS_API void bs_browse(bs_server*, const char* html, const char* options);
BS_API void bs_page_file(bs_server*, const char* name, const uint8_t* data, int32_t length);
// Offers the player a file to keep, under this name.
BS_API void bs_save(bs_server*, const char* name, const uint8_t* data, int32_t length);
BS_API void bs_winset(bs_server*, const char* control, const char* params);
BS_API void bs_winclone(bs_server*, const char* control, const char* clone);
// Questions, each answered by a BS_ANSWER with the id. exists: asks for the control's type, "" when there is none.
// How large the text would be as maptext, wrapped at width (0: not wrapped)
BS_API void bs_measure(bs_server*, uint32_t id, const char* text, int32_t width);
BS_API void bs_winget(bs_server*, uint32_t id, const char* control, const char* property, int32_t exists);
BS_API void bs_alert(bs_server*, uint32_t id, const char* title, const char* message, const char* const buttons[3]);
// With choices the player picks one, answered by its place from 0, and types only says whether they may cancel.
BS_API void bs_input(bs_server*, uint32_t id, const char* title, const char* message, const char* value, uint32_t types,
                     const char* const* choices, int32_t choice_count);

#ifdef __cplusplus
}
#endif
