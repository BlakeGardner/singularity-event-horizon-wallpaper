/* Shader-pack host. The pack's look lives entirely in its manifest and GLSL;
 * this only runs it. */

#include "pack_host.h"

#include <epoxy/gl.h>
#include <json-glib/json-glib.h>
#include <math.h>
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

/* Limits on what a pack may ask for. Generous for real packs, small enough
 * that a hostile or broken manifest cannot make the host allocate wildly. */
#define MAX_ITEMS      64      /* parameters, options, buffers, passes */
#define MAX_INPUTS     8       /* samplers bound by one pass */
#define MAX_BUFFER_SCALE 4.0

static gboolean fail (char **error, const char *format, ...) G_GNUC_PRINTF (2, 3);

static gboolean
fail (char **error, const char *format, ...)
{
    va_list args;
    va_start (args, format);
    if (error != NULL && *error == NULL) *error = g_strdup_vprintf (format, args);
    va_end (args);
    return FALSE;
}

/* Typed lookups that never trust the file. Each returns FALSE with a message
 * when the member is present but has the wrong JSON type; an absent member
 * yields the fallback (NULL for arrays and objects). */

static JsonNode *
member (JsonObject *o, const char *name)
{
    return json_object_has_member (o, name) ? json_object_get_member (o, name) : NULL;
}

static gboolean
node_number (JsonNode *n, double *out)
{
    if (n == NULL || !JSON_NODE_HOLDS_VALUE (n)) return FALSE;
    GType t = json_node_get_value_type (n);
    if (t != G_TYPE_INT64 && t != G_TYPE_DOUBLE) return FALSE;
    double v = json_node_get_double (n);
    if (!isfinite (v)) return FALSE;
    *out = v;
    return TRUE;
}

static gboolean
want_string (JsonObject *o, const char *name, const char *fallback, const char **out, const char *where, char **error)
{
    JsonNode *n = member (o, name);
    *out = fallback;
    if (n == NULL) return TRUE;
    if (!JSON_NODE_HOLDS_VALUE (n) || json_node_get_value_type (n) != G_TYPE_STRING)
        return fail (error, "%s: \"%s\" must be text", where, name);
    *out = json_node_get_string (n);
    return TRUE;
}

static gboolean
want_number (JsonObject *o, const char *name, double fallback, double *out, const char *where, char **error)
{
    JsonNode *n = member (o, name);
    *out = fallback;
    if (n == NULL) return TRUE;
    if (!node_number (n, out)) return fail (error, "%s: \"%s\" must be a number", where, name);
    return TRUE;
}

static gboolean
want_array (JsonObject *o, const char *name, JsonArray **out, const char *where, char **error)
{
    JsonNode *n = member (o, name);
    *out = NULL;
    if (n == NULL) return TRUE;
    if (!JSON_NODE_HOLDS_ARRAY (n)) return fail (error, "%s: \"%s\" must be a list", where, name);
    *out = json_node_get_array (n);
    if (json_array_get_length (*out) > MAX_ITEMS)
        return fail (error, "%s: \"%s\" has more than %d entries", where, name, MAX_ITEMS);
    return TRUE;
}

static gboolean
want_object (JsonObject *o, const char *name, JsonObject **out, const char *where, char **error)
{
    JsonNode *n = member (o, name);
    *out = NULL;
    if (n == NULL) return TRUE;
    if (!JSON_NODE_HOLDS_OBJECT (n)) return fail (error, "%s: \"%s\" must be an object", where, name);
    *out = json_node_get_object (n);
    return TRUE;
}

static JsonObject *
element_object (JsonArray *a, guint i)
{
    JsonNode *n = json_array_get_element (a, i);
    return n != NULL && JSON_NODE_HOLDS_OBJECT (n) ? json_node_get_object (n) : NULL;
}

/* "uniforms": { name: number | [1 to 4 numbers] }. Always sets *out. */
static gboolean
parse_uniforms (JsonObject *parent, GArray **out, const char *where, char **error)
{
    *out = g_array_new (FALSE, TRUE, sizeof (Uniform));
    JsonObject *obj;
    if (!want_object (parent, "uniforms", &obj, where, error)) return FALSE;
    if (obj == NULL) return TRUE;

    gboolean ok = TRUE;
    GList *names = json_object_get_members (obj);
    for (GList *l = names; ok && l != NULL; l = l->next) {
        Uniform u = { NULL, 1, { 0 } };
        double v = 0.0;
        JsonNode *node = json_object_get_member (obj, l->data);
        if (node != NULL && JSON_NODE_HOLDS_ARRAY (node)) {
            JsonArray *a = json_node_get_array (node);
            guint n = json_array_get_length (a);
            ok = n >= 1 && n <= 4;
            for (guint i = 0; ok && i < n; i++) {
                ok = node_number (json_array_get_element (a, i), &v);
                u.v[i] = (float) v;
            }
            u.n = (int) n;
        } else {
            ok = node_number (node, &v);
            u.v[0] = (float) v;
        }
        if (!ok) {
            fail (error, "%s: uniform \"%s\" must be a number or a list of 1 to 4 numbers", where, (const char *) l->data);
            break;
        }
        u.name = g_strdup (l->data);
        g_array_append_val (*out, u);
    }
    g_list_free (names);
    return ok;
}

static int
find_buffer (EhHost *h, const char *id)
{
    for (guint i = 0; i < h->buffers->len; i++) {
        const char *other = g_array_index (h->buffers, Buffer, i).id;
        if (other != NULL && g_str_equal (other, id)) return (int) i;
    }
    return -1;
}

/* Each parse_* appends its blank record first, so eh_host_free owns whatever
 * was filled in when a later check fails. */

static gboolean
parse_parameter (EhHost *h, JsonObject *o, guint index, char **error)
{
    g_autofree char *where = g_strdup_printf ("parameter %u", index);
    if (o == NULL) return fail (error, "%s: must be an object", where);

    Param blank = { 0 };
    g_array_append_val (h->params, blank);
    Param *p = &g_array_index (h->params, Param, h->params->len - 1);
    p->options = g_array_new (FALSE, TRUE, sizeof (Option));

    const char *id, *text, *type;
    if (!want_string (o, "id", NULL, &id, where, error)) return FALSE;
    if (id == NULL || *id == '\0') return fail (error, "%s: needs an \"id\"", where);
    for (guint i = 0; i + 1 < h->params->len; i++)
        if (g_str_equal (g_array_index (h->params, Param, i).id, id))
            return fail (error, "%s: the id \"%s\" is used twice", where, id);
    p->id = g_strdup (id);
    if (!want_string (o, "label", id, &text, where, error)) return FALSE;
    p->label = g_strdup (text);
    if (!want_string (o, "uniform", NULL, &text, where, error)) return FALSE;
    p->uniform = g_strdup (text);
    if (!want_string (o, "builtin", NULL, &text, where, error)) return FALSE;
    p->builtin = g_strdup (text);
    if (!want_string (o, "type", "float", &type, where, error)) return FALSE;

    if (g_str_equal (type, "choice")) {
        p->is_choice = TRUE;
        const char *def;
        JsonArray *opts;
        if (!want_string (o, "default", NULL, &def, where, error)) return FALSE;
        if (!want_array (o, "options", &opts, where, error)) return FALSE;
        if (opts == NULL || json_array_get_length (opts) == 0) return fail (error, "%s: a choice needs \"options\"", where);
        gboolean found = FALSE;
        for (guint j = 0; j < json_array_get_length (opts); j++) {
            JsonObject *oo = element_object (opts, j);
            if (oo == NULL) return fail (error, "%s: option %u must be an object", where, j);
            Option blank_option = { 0 };
            g_array_append_val (p->options, blank_option);
            Option *opt = &g_array_index (p->options, Option, j);
            const char *oid;
            if (!want_string (oo, "id", NULL, &oid, where, error)) return FALSE;
            if (oid == NULL || *oid == '\0') return fail (error, "%s: option %u needs an \"id\"", where, j);
            for (guint k = 0; k < j; k++)
                if (g_str_equal (g_array_index (p->options, Option, k).id, oid))
                    return fail (error, "%s: the option \"%s\" is listed twice", where, oid);
            opt->id = g_strdup (oid);
            if (!want_string (oo, "label", oid, &text, where, error)) return FALSE;
            opt->label = g_strdup (text);
            if (!parse_uniforms (oo, &opt->uniforms, where, error)) return FALSE;
            if (def != NULL && g_str_equal (oid, def)) { p->choice = j; found = TRUE; }
        }
        if (!found) return fail (error, "%s: \"default\" must name one of its options", where);
        return TRUE;
    }
    if (!g_str_equal (type, "float")) return fail (error, "%s: unknown type \"%s\"", where, type);

    if (member (o, "default") == NULL) return fail (error, "%s: needs a \"default\"", where);
    if (!want_number (o, "default", 0.0, &p->value, where, error)) return FALSE;
    if (!want_number (o, "min", -G_MAXDOUBLE, &p->min, where, error)) return FALSE;
    if (!want_number (o, "max", G_MAXDOUBLE, &p->max, where, error)) return FALSE;
    if (!want_number (o, "step", 0.01, &p->step, where, error)) return FALSE;
    if (p->min > p->max) return fail (error, "%s: \"min\" is above \"max\"", where);
    if (p->step <= 0.0) return fail (error, "%s: \"step\" must be above zero", where);
    if (p->value < p->min || p->value > p->max) return fail (error, "%s: \"default\" is outside min and max", where);
    return TRUE;
}

static gboolean
parse_buffer (EhHost *h, JsonObject *o, guint index, char **error)
{
    g_autofree char *where = g_strdup_printf ("buffer %u", index);
    if (o == NULL) return fail (error, "%s: must be an object", where);

    const char *id, *format;
    if (!want_string (o, "id", NULL, &id, where, error)) return FALSE;
    if (id == NULL || *id == '\0') return fail (error, "%s: needs an \"id\"", where);
    if (g_str_equal (id, "screen")) return fail (error, "%s: \"screen\" is reserved for the output", where);
    if (find_buffer (h, id) >= 0) return fail (error, "%s: the id \"%s\" is used twice", where, id);

    Buffer b = { 0 };
    if (!want_number (o, "scale", 1.0, &b.scale, where, error)) return FALSE;
    if (b.scale <= 0.0 || b.scale > MAX_BUFFER_SCALE)
        return fail (error, "%s: \"scale\" must be above 0 and at most %g", where, MAX_BUFFER_SCALE);
    if (!want_string (o, "format", "rgba8", &format, where, error)) return FALSE;
    if (g_str_equal (format, "rgba16f")) b.want_float = TRUE;
    else if (!g_str_equal (format, "rgba8")) return fail (error, "%s: unknown format \"%s\"", where, format);
    b.id = g_strdup (id);
    g_array_append_val (h->buffers, b);
    return TRUE;
}

static gboolean
parse_pass (EhHost *h, const char *dir, JsonObject *o, guint index, char **error)
{
    g_autofree char *where = g_strdup_printf ("pass %u", index);
    if (o == NULL) return fail (error, "%s: must be an object", where);

    Pass blank = { 0 };
    g_array_append_val (h->passes, blank);
    Pass *pass = &g_array_index (h->passes, Pass, h->passes->len - 1);
    pass->inputs = g_array_new (FALSE, TRUE, sizeof (Input));
    if (!parse_uniforms (o, &pass->uniforms, where, error)) return FALSE;

    const char *shader, *target, *blend;
    if (!want_string (o, "shader", NULL, &shader, where, error)) return FALSE;
    if (!want_string (o, "target", NULL, &target, where, error)) return FALSE;
    if (!want_string (o, "blend", NULL, &blend, where, error)) return FALSE;
    if (shader == NULL || *shader == '\0') return fail (error, "%s: needs a \"shader\"", where);
    if (target == NULL) return fail (error, "%s: needs a \"target\"", where);

    pass->target = g_str_equal (target, "screen") ? -1 : find_buffer (h, target);
    if (pass->target == -1 && !g_str_equal (target, "screen"))
        return fail (error, "%s: unknown target buffer \"%s\"", where, target);
    if (blend != NULL && !g_str_equal (blend, "add")) return fail (error, "%s: unknown blend \"%s\"", where, blend);
    pass->additive = blend != NULL;

    JsonObject *ins;
    if (!want_object (o, "inputs", &ins, where, error)) return FALSE;
    if (ins != NULL) {
        if (json_object_get_size (ins) > MAX_INPUTS)
            return fail (error, "%s: more than %d inputs", where, MAX_INPUTS);
        gboolean ok = TRUE;
        GList *names = json_object_get_members (ins);
        for (GList *l = names; ok && l != NULL; l = l->next) {
            const char *id;
            int b = -1;
            ok = want_string (ins, l->data, NULL, &id, where, error) && id != NULL;
            if (ok) b = find_buffer (h, id);
            if (ok && b < 0) ok = fail (error, "%s: unknown input buffer \"%s\"", where, id);
            if (ok && b == pass->target) ok = fail (error, "%s: reads and writes buffer \"%s\" at once", where, id);
            if (ok) {
                Input in = { g_strdup (l->data), (guint) b };
                g_array_append_val (pass->inputs, in);
            }
        }
        g_list_free (names);
        if (!ok) return fail (error, "%s: every input must name a buffer", where);
    }

    /* Shader paths stay inside the pack folder: relative, with no ".." part. */
    g_auto (GStrv) parts = g_strsplit (shader, "/", -1);
    gboolean inside = !g_path_is_absolute (shader) && strchr (shader, '\\') == NULL;
    for (guint i = 0; inside && parts[i] != NULL; i++)
        inside = !g_str_equal (parts[i], "..");
    if (!inside) return fail (error, "%s: shader path \"%s\" must stay inside the pack", where, shader);

    guint pi;
    for (pi = 0; pi < h->programs->len; pi++)
        if (g_str_equal (g_array_index (h->programs, Program, pi).path, shader)) break;
    if (pi == h->programs->len) {
        Program prog = { NULL, NULL, 0 };
        g_autofree char *file = g_build_filename (dir, shader, NULL);
        g_autoptr (GError) err = NULL;
        if (!g_file_get_contents (file, &prog.source, NULL, &err)) return fail (error, "%s: %s", where, err->message);
        prog.path = g_strdup (shader);
        g_array_append_val (h->programs, prog);
    }
    pass->program = pi;
    return TRUE;
}

static gboolean
parse (EhHost *h, const char *dir, JsonObject *root, char **error)
{
    const char *where = "wallpaper.json";
    double format = 0.0;
    if (!node_number (member (root, "format"), &format) || format != 1.0)
        return fail (error, "%s: unsupported pack format (this host reads format 1)", where);

    const char *name;
    if (!want_string (root, "name", "Wallpaper", &name, where, error)) return FALSE;
    h->name = g_strdup (name);
    if (!want_number (root, "fps", 30.0, &h->fps, where, error)) return FALSE;
    if (h->fps <= 0.0) return fail (error, "%s: \"fps\" must be above zero", where);
    if (!want_number (root, "scale", 1.0, &h->scale, where, error)) return FALSE;
    if (h->scale <= 0.0) return fail (error, "%s: \"scale\" must be above zero", where);
    h->scale = CLAMP (h->scale, 0.1, 1.0);

    JsonArray *arr;
    if (!want_array (root, "parameters", &arr, where, error)) return FALSE;
    for (guint i = 0; arr != NULL && i < json_array_get_length (arr); i++)
        if (!parse_parameter (h, element_object (arr, i), i, error)) return FALSE;

    if (!want_array (root, "buffers", &arr, where, error)) return FALSE;
    for (guint i = 0; arr != NULL && i < json_array_get_length (arr); i++)
        if (!parse_buffer (h, element_object (arr, i), i, error)) return FALSE;

    if (!want_array (root, "passes", &arr, where, error)) return FALSE;
    if (arr == NULL || json_array_get_length (arr) == 0) return fail (error, "%s: needs at least one pass", where);
    gboolean has_screen = FALSE;
    for (guint i = 0; i < json_array_get_length (arr); i++) {
        if (!parse_pass (h, dir, element_object (arr, i), i, error)) return FALSE;
        has_screen |= g_array_index (h->passes, Pass, h->passes->len - 1).target == -1;
    }
    if (!has_screen) return fail (error, "%s: no pass targets \"screen\"", where);
    return TRUE;
}

EhHost *
eh_host_load (const char *pack_dir, char **error)
{
    g_autofree char *unused = NULL;
    if (error == NULL) error = &unused;      /* so fail() always has somewhere to write */
    *error = NULL;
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
        for (guint j = 0; p->options != NULL && j < p->options->len; j++) {
            Option *o = &g_array_index (p->options, Option, j);
            g_free (o->id); g_free (o->label);
            free_uniforms (o->uniforms);
        }
        if (p->options != NULL) g_array_free (p->options, TRUE);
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
            /* a plain decimal number and nothing else: no "nan", "inf", hex or trailing text */
            if (*value == '\0' || strspn (value, "+-0123456789.eE") != strlen (value)) return FALSE;
            char *end = NULL;
            double v = g_ascii_strtod (value, &end);
            if (end == value || *end != '\0' || !isfinite (v)) return FALSE;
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
