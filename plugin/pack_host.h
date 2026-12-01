/* Shader-pack host: loads wallpaper.json and runs its passes with OpenGL. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct _EhHost EhHost;

/* Parse the pack in `pack_dir`. No GL needed. Returns NULL and sets `error`. */
EhHost     *eh_host_load       (const char *pack_dir, char **error);
void        eh_host_free       (EhHost *host);

const char *eh_host_get_name   (EhHost *host);
double      eh_host_get_fps    (EhHost *host);     /* the pack's frame-rate cap */
double      eh_host_get_time_scale (EhHost *host); /* value of the "time_scale" parameter */
/* Set a parameter from text ("0.5", or a choice id). FALSE if it does not apply. */
gboolean    eh_host_set        (EhHost *host, const char *id, const char *value);

/* The next three need a current GL context (3.3 core or ES 3.0). */
gboolean    eh_host_realize    (EhHost *host, char **error);
void        eh_host_unrealize  (EhHost *host);
/* Draws into the framebuffer bound on entry, `width` x `height` pixels. */
void        eh_host_render     (EhHost *host, double time, int width, int height);

G_END_DECLS
