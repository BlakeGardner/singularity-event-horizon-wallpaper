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

/* The parameters, in manifest order, for building a settings UI. A parameter
 * is either a float (min/max/step/value) or a choice (options, choice index). */
guint       eh_host_get_n_params       (EhHost *host);
const char *eh_host_param_id           (EhHost *host, guint i);
const char *eh_host_param_label        (EhHost *host, guint i);
gboolean    eh_host_param_is_choice    (EhHost *host, guint i);
double      eh_host_param_min          (EhHost *host, guint i);
double      eh_host_param_max          (EhHost *host, guint i);
double      eh_host_param_step         (EhHost *host, guint i);
double      eh_host_param_value        (EhHost *host, guint i);
guint       eh_host_param_choice       (EhHost *host, guint i);
guint       eh_host_param_n_options    (EhHost *host, guint i);
const char *eh_host_param_option_id    (EhHost *host, guint i, guint j);
const char *eh_host_param_option_label (EhHost *host, guint i, guint j);

/* The next three need a current GL context (3.3 core or ES 3.0). */
gboolean    eh_host_realize    (EhHost *host, char **error);
void        eh_host_unrealize  (EhHost *host);
/* Draws into the framebuffer bound on entry, `width` x `height` pixels. */
void        eh_host_render     (EhHost *host, double time, int width, int height);

G_END_DECLS
