/* Shader-pack host. Mirrors viewer/src/render.rs and index.html: the pack's
 * look lives entirely in its manifest and GLSL; this only runs it. */

#include "pack_host.h"

#include <epoxy/gl.h>
#include <json-glib/json-glib.h>
#include <string.h>

typedef struct { char *name; int n; float v[4]; } Uniform;
typedef struct { char *id, *label; GArray *uniforms; } Option;
typedef struct {
    char *id, *label, *uniform, *builtin;
    gboolean is_choice;
    double value, min, max, step;
    guint choice;
    GArray *options;            /* Option */
} Param;
typedef struct { char *id; double scale; gboolean want_float; GLuint tex, fbo; int w, h; } Buffer;
typedef struct { char *name; guint buffer; } Input;
typedef struct {
    guint program;              /* index into programs */
    int target;                 /* buffer index, or -1 for the screen */
    GArray *inputs;             /* Input */
    GArray *uniforms;           /* Uniform */
    gboolean additive;
} Pass;
typedef struct { char *path, *source; GLuint id; } Program;

struct _EhHost {
    char *name;
    double fps, scale;
    GArray *params, *buffers, *passes, *programs;
    GLuint vao;
    int render_w, render_h;
    gboolean realized;
};

static const char VERTEX[] =
    "void main(){\n"
    "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
    "  gl_Position = vec4(p * 2. - 1., 0., 1.);\n"
    "}\n";

/* ---------- manifest ---------- */

static GArray *
parse_uniforms (JsonObject *obj)
{
    GArray *out = g_array_new (FALSE, TRUE, sizeof (Uniform));
    if (obj == NULL) return out;
    GList *names = json_object_get_members (obj);
    for (GList *l = names; l != NULL; l = l->next) {
        Uniform u = { g_strdup (l->data), 1, { 0 } };
        JsonNode *node = json_object_get_member (obj, l->data);
        if (JSON_NODE_HOLDS_ARRAY (node)) {
            JsonArray *a = json_node_get_array (node);
            u.n = MIN ((int) json_array_get_length (a), 4);
            for (int i = 0; i < u.n; i++) u.v[i] = (float) json_array_get_double_element (a, i);
        } else {
            u.v[0] = (float) json_node_get_double (node);
        }
        g_array_append_val (out, u);
    }
    g_list_free (names);
    return out;
}

static int
find_buffer (EhHost *h, const char *id)
{
    for (guint i = 0; i < h->buffers->len; i++)
        if (g_str_equal (g_array_index (h->buffers, Buffer, i).id, id)) return (int) i;
    return -1;
}

static gboolean
fail (char **error, const char *format, ...)
{
    va_list args;
    va_start (args, format);
    if (error != NULL) *error = g_strdup_vprintf (format, args);
    va_end (args);
    return FALSE;
}

static gboolean
parse (EhHost *h, const char *dir, JsonObject *root, char **error)
{
    if (json_object_get_int_member_with_default (root, "format", 0) != 1)
        return fail (error, "unsupported pack format");
    h->name  = g_strdup (json_object_get_string_member_with_default (root, "name", "Wallpaper"));
    h->fps   = json_object_get_double_member_with_default (root, "fps", 30.0);
    h->scale = CLAMP (json_object_get_double_member_with_default (root, "scale", 1.0), 0.1, 1.0);

    JsonArray *arr = json_object_has_member (root, "parameters") ? json_object_get_array_member (root, "parameters") : NULL;
    for (guint i = 0; arr != NULL && i < json_array_get_length (arr); i++) {
        JsonObject *o = json_array_get_object_element (arr, i);
        Param p = { 0 };
        p.id      = g_strdup (json_object_get_string_member_with_default (o, "id", ""));
        p.label   = g_strdup (json_object_get_string_member_with_default (o, "label", p.id));
        p.uniform = g_strdup (json_object_get_string_member_with_default (o, "uniform", NULL));
        p.builtin = g_strdup (json_object_get_string_member_with_default (o, "builtin", NULL));
        p.is_choice = g_strcmp0 (json_object_get_string_member_with_default (o, "type", "float"), "choice") == 0;
        p.min = json_object_get_double_member_with_default (o, "min", -G_MAXDOUBLE);
        p.max = json_object_get_double_member_with_default (o, "max", G_MAXDOUBLE);
        p.step = json_object_get_double_member_with_default (o, "step", 0.01);
        p.options = g_array_new (FALSE, TRUE, sizeof (Option));
        if (p.is_choice) {
            const char *def = json_object_get_string_member_with_default (o, "default", "");
            JsonArray *opts = json_object_has_member (o, "options") ? json_object_get_array_member (o, "options") : NULL;
            for (guint j = 0; opts != NULL && j < json_array_get_length (opts); j++) {
                JsonObject *oo = json_array_get_object_element (opts, j);
                const char *oid = json_object_get_string_member_with_default (oo, "id", "");
                Option opt = { g_strdup (oid),
                               g_strdup (json_object_get_string_member_with_default (oo, "label", oid)),
                               parse_uniforms (json_object_has_member (oo, "uniforms") ? json_object_get_object_member (oo, "uniforms") : NULL) };
                if (g_str_equal (opt.id, def)) p.choice = j;
                g_array_append_val (p.options, opt);
            }
            if (p.options->len == 0) return fail (error, "parameter \"%s\" has no options", p.id);
        } else {
            p.value = json_object_get_double_member_with_default (o, "default", 0.0);
        }
        g_array_append_val (h->params, p);
    }

    if (!json_object_has_member (root, "buffers") || !json_object_has_member (root, "passes"))
        return fail (error, "the manifest needs \"buffers\" and \"passes\"");
    arr = json_object_get_array_member (root, "buffers");
    for (guint i = 0; i < json_array_get_length (arr); i++) {
        JsonObject *o = json_array_get_object_element (arr, i);
        Buffer b = { 0 };
        b.id = g_strdup (json_object_get_string_member_with_default (o, "id", ""));
        b.scale = json_object_get_double_member_with_default (o, "scale", 1.0);
        b.want_float = g_strcmp0 (json_object_get_string_member_with_default (o, "format", "rgba8"), "rgba16f") == 0;
        g_array_append_val (h->buffers, b);
    }

    gboolean has_screen = FALSE;
    arr = json_object_get_array_member (root, "passes");
    for (guint i = 0; i < json_array_get_length (arr); i++) {
        JsonObject *o = json_array_get_object_element (arr, i);
        const char *shader = json_object_get_string_member_with_default (o, "shader", "");
        const char *target = json_object_get_string_member_with_default (o, "target", "");
        Pass pass = { 0 };
        pass.target = g_str_equal (target, "screen") ? -1 : find_buffer (h, target);
        if (pass.target == -1 && !g_str_equal (target, "screen"))
            return fail (error, "pass %u: unknown target buffer \"%s\"", i, target);
        has_screen |= pass.target == -1;
        pass.additive = g_strcmp0 (json_object_get_string_member_with_default (o, "blend", NULL), "add") == 0;
        pass.uniforms = parse_uniforms (json_object_has_member (o, "uniforms") ? json_object_get_object_member (o, "uniforms") : NULL);
        pass.inputs = g_array_new (FALSE, TRUE, sizeof (Input));
        g_array_append_val (h->passes, pass);   /* appended now so eh_host_free owns it on error */
        Pass *stored = &g_array_index (h->passes, Pass, h->passes->len - 1);

        if (json_object_has_member (o, "inputs")) {
            JsonObject *ins = json_object_get_object_member (o, "inputs");
            GList *names = json_object_get_members (ins);
            for (GList *l = names; l != NULL; l = l->next) {
                const char *id = json_object_get_string_member (ins, l->data);
                int b = find_buffer (h, id);
                if (b < 0 || b == stored->target) {
                    g_list_free (names);
                    return fail (error, "pass %u: bad input buffer \"%s\"", i, id);
                }
                Input in = { g_strdup (l->data), (guint) b };
                g_array_append_val (stored->inputs, in);
            }
            g_list_free (names);
        }

        /* shader paths stay inside the pack folder */
        if (g_path_is_absolute (shader) || strstr (shader, "..") != NULL || *shader == '\0')
            return fail (error, "pass %u: shader path \"%s\" must stay inside the pack", i, shader);
        guint pi;
        for (pi = 0; pi < h->programs->len; pi++)
            if (g_str_equal (g_array_index (h->programs, Program, pi).path, shader)) break;
        if (pi == h->programs->len) {
            Program prog = { g_strdup (shader), NULL, 0 };
            g_autofree char *file = g_build_filename (dir, shader, NULL);
            g_autoptr (GError) err = NULL;
            if (!g_file_get_contents (file, &prog.source, NULL, &err)) {
                g_free (prog.path);
                return fail (error, "%s", err->message);
            }
            g_array_append_val (h->programs, prog);
        }
        stored->program = pi;
    }
    if (!has_screen) return fail (error, "the pack has no pass that targets \"screen\"");
    return TRUE;
}

EhHost *
eh_host_load (const char *pack_dir, char **error)
{
    if (error != NULL) *error = NULL;
    g_autofree char *path = g_build_filename (pack_dir, "wallpaper.json", NULL);
    g_autoptr (JsonParser) parser = json_parser_new ();
    g_autoptr (GError) err = NULL;
    if (!json_parser_load_from_file (parser, path, &err)) {
        fail (error, "%s", err->message);
        return NULL;
    }
    JsonNode *root = json_parser_get_root (parser);
    if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root)) {
        fail (error, "%s: not a JSON object", path);
        return NULL;
    }
    EhHost *h = g_new0 (EhHost, 1);
    h->params   = g_array_new (FALSE, TRUE, sizeof (Param));
    h->buffers  = g_array_new (FALSE, TRUE, sizeof (Buffer));
    h->passes   = g_array_new (FALSE, TRUE, sizeof (Pass));
    h->programs = g_array_new (FALSE, TRUE, sizeof (Program));
    if (!parse (h, pack_dir, json_node_get_object (root), error)) {
        eh_host_free (h);
        return NULL;
    }
    return h;
}

static void
free_uniforms (GArray *a)
{
    if (a == NULL) return;
    for (guint i = 0; i < a->len; i++) g_free (g_array_index (a, Uniform, i).name);
    g_array_free (a, TRUE);
}

void
eh_host_free (EhHost *h)
{
    if (h == NULL) return;
    for (guint i = 0; i < h->params->len; i++) {
        Param *p = &g_array_index (h->params, Param, i);
        for (guint j = 0; j < p->options->len; j++) {
            Option *o = &g_array_index (p->options, Option, j);
            g_free (o->id); g_free (o->label);
            free_uniforms (o->uniforms);
        }
        g_array_free (p->options, TRUE);
        g_free (p->id); g_free (p->label); g_free (p->uniform); g_free (p->builtin);
    }
    for (guint i = 0; i < h->buffers->len; i++) g_free (g_array_index (h->buffers, Buffer, i).id);
    for (guint i = 0; i < h->passes->len; i++) {
        Pass *p = &g_array_index (h->passes, Pass, i);
        for (guint j = 0; p->inputs != NULL && j < p->inputs->len; j++) g_free (g_array_index (p->inputs, Input, j).name);
        if (p->inputs != NULL) g_array_free (p->inputs, TRUE);
        free_uniforms (p->uniforms);
    }
    for (guint i = 0; i < h->programs->len; i++) {
        Program *p = &g_array_index (h->programs, Program, i);
        g_free (p->path); g_free (p->source);
    }
    g_array_free (h->params, TRUE);
    g_array_free (h->buffers, TRUE);
    g_array_free (h->passes, TRUE);
    g_array_free (h->programs, TRUE);
    g_free (h->name);
    g_free (h);
}

const char *eh_host_get_name (EhHost *h) { return h->name; }
double      eh_host_get_fps  (EhHost *h) { return CLAMP (h->fps, 1.0, 240.0); }

double
eh_host_get_time_scale (EhHost *h)
{
    for (guint i = 0; i < h->params->len; i++) {
        Param *p = &g_array_index (h->params, Param, i);
        if (!p->is_choice && g_strcmp0 (p->builtin, "time_scale") == 0) return p->value;
    }
    return 1.0;
}

gboolean
eh_host_set (EhHost *h, const char *id, const char *value)
{
    for (guint i = 0; i < h->params->len; i++) {
        Param *p = &g_array_index (h->params, Param, i);
        if (!g_str_equal (p->id, id)) continue;
        if (!p->is_choice) {
            char *end = NULL;
            double v = g_ascii_strtod (value, &end);
            if (end == value) return FALSE;
            p->value = CLAMP (v, p->min, p->max);
            return TRUE;
        }
        for (guint j = 0; j < p->options->len; j++)
            if (g_str_equal (g_array_index (p->options, Option, j).id, value)) { p->choice = j; return TRUE; }
        return FALSE;
    }
    return FALSE;
}

/* ---------- parameter listing, for a settings UI ---------- */

#define PARAM(h, i) (&g_array_index ((h)->params, Param, (i)))

guint       eh_host_get_n_params      (EhHost *h)          { return h->params->len; }
const char *eh_host_param_id          (EhHost *h, guint i) { return PARAM (h, i)->id; }
const char *eh_host_param_label       (EhHost *h, guint i) { return PARAM (h, i)->label; }
gboolean    eh_host_param_is_choice   (EhHost *h, guint i) { return PARAM (h, i)->is_choice; }
double      eh_host_param_min         (EhHost *h, guint i) { return PARAM (h, i)->min; }
double      eh_host_param_max         (EhHost *h, guint i) { return PARAM (h, i)->max; }
double      eh_host_param_step        (EhHost *h, guint i) { return PARAM (h, i)->step; }
double      eh_host_param_value       (EhHost *h, guint i) { return PARAM (h, i)->value; }
guint       eh_host_param_choice      (EhHost *h, guint i) { return PARAM (h, i)->choice; }
guint       eh_host_param_n_options   (EhHost *h, guint i) { return PARAM (h, i)->options->len; }
const char *eh_host_param_option_id   (EhHost *h, guint i, guint j) { return g_array_index (PARAM (h, i)->options, Option, j).id; }
const char *eh_host_param_option_label (EhHost *h, guint i, guint j) { return g_array_index (PARAM (h, i)->options, Option, j).label; }

/* ---------- GL ---------- */

static GLuint
compile (GLenum kind, const char *header, const char *source, const char *label, char **error)
{
    GLuint s = glCreateShader (kind);
    const char *parts[2] = { header, source };
    glShaderSource (s, 2, parts, NULL);
    glCompileShader (s);
    GLint ok = 0;
    glGetShaderiv (s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048] = "";
        glGetShaderInfoLog (s, sizeof log, NULL, log);
        fail (error, "%s:\n%s", label, log);
        glDeleteShader (s);
        return 0;
    }
    return s;
}

gboolean
eh_host_realize (EhHost *h, char **error)
{
    if (error != NULL) *error = NULL;
    /* The pack's GLSL carries no #version line; use the one this context speaks. */
    const char *header = epoxy_is_desktop_gl ()
        ? "#version 330 core\n#line 1\n"
        : "#version 300 es\nprecision highp float;\nprecision highp sampler2D;\n#line 1\n";

    for (guint i = 0; i < h->programs->len; i++) {
        Program *p = &g_array_index (h->programs, Program, i);
        GLuint vs = compile (GL_VERTEX_SHADER, header, VERTEX, "host vertex shader", error);
        if (vs == 0) return FALSE;
        GLuint fs = compile (GL_FRAGMENT_SHADER, header, p->source, p->path, error);
        if (fs == 0) { glDeleteShader (vs); return FALSE; }
        p->id = glCreateProgram ();
        glAttachShader (p->id, vs);
        glAttachShader (p->id, fs);
        glLinkProgram (p->id);
        glDeleteShader (vs);
        glDeleteShader (fs);
        GLint ok = 0;
        glGetProgramiv (p->id, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[2048] = "";
            glGetProgramInfoLog (p->id, sizeof log, NULL, log);
            return fail (error, "%s:\n%s", p->path, log);
        }
    }
    glGenVertexArrays (1, &h->vao);   /* core profile needs one bound, even with no attributes */
    h->realized = TRUE;
    return TRUE;
}

static void
drop_buffers (EhHost *h)
{
    for (guint i = 0; i < h->buffers->len; i++) {
        Buffer *b = &g_array_index (h->buffers, Buffer, i);
        if (b->tex != 0) glDeleteTextures (1, &b->tex);
        if (b->fbo != 0) glDeleteFramebuffers (1, &b->fbo);
        b->tex = b->fbo = 0;
    }
    h->render_w = h->render_h = 0;
}

void
eh_host_unrealize (EhHost *h)
{
    if (!h->realized) return;
    drop_buffers (h);
    for (guint i = 0; i < h->programs->len; i++) {
        Program *p = &g_array_index (h->programs, Program, i);
        if (p->id != 0) glDeleteProgram (p->id);
        p->id = 0;
    }
    if (h->vao != 0) glDeleteVertexArrays (1, &h->vao);
    h->vao = 0;
    h->realized = FALSE;
}

static void
make_buffer (Buffer *b, gboolean use_float)
{
    glGenTextures (1, &b->tex);
    glBindTexture (GL_TEXTURE_2D, b->tex);
    glTexImage2D (GL_TEXTURE_2D, 0, use_float ? GL_RGBA16F : GL_RGBA8, b->w, b->h, 0,
                  GL_RGBA, use_float ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE, NULL);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers (1, &b->fbo);
    glBindFramebuffer (GL_FRAMEBUFFER, b->fbo);
    glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, b->tex, 0);
}

static void
allocate (EhHost *h, int w, int h_px)
{
    if (h->render_w == w && h->render_h == h_px) return;
    drop_buffers (h);
    h->render_w = w;
    h->render_h = h_px;
    for (guint i = 0; i < h->buffers->len; i++) {
        Buffer *b = &g_array_index (h->buffers, Buffer, i);
        b->w = MAX (2, (int) (w * b->scale + 0.5));
        b->h = MAX (2, (int) (h_px * b->scale + 0.5));
        make_buffer (b, b->want_float);
        if (b->want_float && glCheckFramebufferStatus (GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            /* no float render targets here (some GLES drivers): fall back to 8-bit */
            glDeleteTextures (1, &b->tex);
            glDeleteFramebuffers (1, &b->fbo);
            make_buffer (b, FALSE);
        }
    }
}

static void
set_uniform (GLuint program, const Uniform *u)
{
    GLint loc = glGetUniformLocation (program, u->name);
    if (loc < 0) return;
    switch (u->n) {
        case 1: glUniform1f (loc, u->v[0]); break;
        case 2: glUniform2fv (loc, 1, u->v); break;
        case 3: glUniform3fv (loc, 1, u->v); break;
        case 4: glUniform4fv (loc, 1, u->v); break;
        default: break;
    }
}

void
eh_host_render (EhHost *h, double time, int width, int height)
{
    if (!h->realized || width < 1 || height < 1) return;

    GLint screen = 0;
    glGetIntegerv (GL_DRAW_FRAMEBUFFER_BINDING, &screen);
    allocate (h, MAX (2, (int) (width * h->scale + 0.5)), MAX (2, (int) (height * h->scale + 0.5)));
    glBindVertexArray (h->vao);
    glDisable (GL_DEPTH_TEST);
    glDisable (GL_SCISSOR_TEST);

    for (guint i = 0; i < h->passes->len; i++) {
        Pass *pass = &g_array_index (h->passes, Pass, i);
        GLuint program = g_array_index (h->programs, Program, pass->program).id;
        int w = width, ht = height;
        if (pass->target >= 0) {
            Buffer *b = &g_array_index (h->buffers, Buffer, pass->target);
            glBindFramebuffer (GL_FRAMEBUFFER, b->fbo);
            w = b->w; ht = b->h;
        } else {
            glBindFramebuffer (GL_FRAMEBUFFER, (GLuint) screen);
        }
        glViewport (0, 0, w, ht);
        glUseProgram (program);
        glUniform2f (glGetUniformLocation (program, "uResolution"), (float) w, (float) ht);
        glUniform1f (glGetUniformLocation (program, "uTime"), (float) time);

        for (guint j = 0; j < h->params->len; j++) {
            Param *p = &g_array_index (h->params, Param, j);
            if (p->is_choice) {
                GArray *us = g_array_index (p->options, Option, p->choice).uniforms;
                for (guint k = 0; k < us->len; k++) set_uniform (program, &g_array_index (us, Uniform, k));
            } else if (p->uniform != NULL) {
                glUniform1f (glGetUniformLocation (program, p->uniform), (float) p->value);
            }
        }
        for (guint j = 0; j < pass->uniforms->len; j++)
            set_uniform (program, &g_array_index (pass->uniforms, Uniform, j));
        for (guint j = 0; j < pass->inputs->len; j++) {
            Input *in = &g_array_index (pass->inputs, Input, j);
            glActiveTexture (GL_TEXTURE0 + j);
            glBindTexture (GL_TEXTURE_2D, g_array_index (h->buffers, Buffer, in->buffer).tex);
            glUniform1i (glGetUniformLocation (program, in->name), (GLint) j);
        }
        if (pass->additive) {
            glEnable (GL_BLEND);
            glBlendFunc (GL_ONE, GL_ONE);
        } else {
            glDisable (GL_BLEND);
        }
        glDrawArrays (GL_TRIANGLES, 0, 3);
    }

    glDisable (GL_BLEND);
    glBindFramebuffer (GL_FRAMEBUFFER, (GLuint) screen);
    glActiveTexture (GL_TEXTURE0);
    glUseProgram (0);
}
