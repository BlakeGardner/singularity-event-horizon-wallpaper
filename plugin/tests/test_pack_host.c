/* Tests for the manifest parser in pack_host.c. No GPU or display needed.
 *
 * The parser runs inside the shell process, so a malformed pack must fail
 * with a message, never crash or log a GLib critical. Run these with
 * G_DEBUG=fatal-criticals (meson.build does) so a critical fails the test. */

#include "../pack_host.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

/* ---------- fixtures ---------- */

/* A pack folder holding `manifest` as wallpaper.json and one shader, s.frag. */
static char *
make_pack (const char *manifest)
{
    g_autoptr (GError) err = NULL;
    char *dir = g_dir_make_tmp ("eh-test-XXXXXX", &err);
    g_assert_no_error (err);
    g_autofree char *json = g_build_filename (dir, "wallpaper.json", NULL);
    g_autofree char *frag = g_build_filename (dir, "s.frag", NULL);
    g_assert_true (g_file_set_contents (json, manifest, -1, NULL));
    g_assert_true (g_file_set_contents (frag, "out vec4 fragColor; void main(){ fragColor = vec4(0.); }\n", -1, NULL));
    return dir;
}

static void
remove_pack (char *dir)
{
    g_autofree char *json = g_build_filename (dir, "wallpaper.json", NULL);
    g_autofree char *frag = g_build_filename (dir, "s.frag", NULL);
    g_remove (json);
    g_remove (frag);
    g_rmdir (dir);
    g_free (dir);
}

/* The three sections every case varies; NULL takes a valid default. */
static char *
manifest (const char *parameters, const char *buffers, const char *passes)
{
    return g_strdup_printf (
        "{\"format\": 1, \"name\": \"Test\", \"fps\": 30, \"scale\": 0.5,"
        " \"parameters\": %s, \"buffers\": %s, \"passes\": %s}",
        parameters ? parameters : "[]",
        buffers ? buffers : "[{\"id\": \"a\", \"scale\": 1, \"format\": \"rgba16f\"}]",
        passes ? passes : "[{\"shader\": \"s.frag\", \"target\": \"a\"},"
                          " {\"shader\": \"s.frag\", \"target\": \"screen\", \"inputs\": {\"uTex\": \"a\"}}]");
}

static EhHost *
load (const char *json)
{
    char *dir = make_pack (json);
    char *error = NULL;
    EhHost *host = eh_host_load (dir, &error);
    if (host == NULL) g_test_message ("load failed: %s", error);
    g_assert_nonnull (host);
    g_assert_null (error);
    remove_pack (dir);
    return host;
}

/* Loading must fail, with a message, and without a crash or a critical. */
static void
rejects (const char *what, const char *json)
{
    char *dir = make_pack (json);
    char *error = NULL;
    EhHost *host = eh_host_load (dir, &error);
    if (host != NULL) {
        g_test_message ("accepted, but should not have: %s", what);
        g_test_fail ();
        eh_host_free (host);
    } else if (error == NULL || *error == '\0') {
        g_test_message ("failed with no message: %s", what);
        g_test_fail ();
    }
    g_free (error);
    remove_pack (dir);
}

static void
rejects_parts (const char *what, const char *parameters, const char *buffers, const char *passes)
{
    g_autofree char *json = manifest (parameters, buffers, passes);
    rejects (what, json);
}

#define FLOAT_PARAM "{\"id\": \"x\", \"label\": \"X\", \"type\": \"float\", \"min\": 0, \"max\": 10, \"step\": 0.5, \"default\": 2, \"uniform\": \"uX\"}"
#define SPEED_PARAM "{\"id\": \"speed\", \"type\": \"float\", \"min\": 0, \"max\": 4, \"step\": 0.05, \"default\": 0.5, \"builtin\": \"time_scale\"}"
#define CHOICE_PARAM "{\"id\": \"pal\", \"label\": \"Palette\", \"type\": \"choice\", \"default\": \"b\", \"options\": [" \
                     "{\"id\": \"a\", \"label\": \"Alpha\", \"uniforms\": {\"uHot\": [1, 0.5, 0.25]}}," \
                     "{\"id\": \"b\", \"label\": \"Beta\", \"uniforms\": {\"uHot\": [0, 0, 1], \"uGain\": 2}}]}"

/* ---------- valid packs ---------- */

static void
test_minimal (void)
{
    g_autofree char *json = manifest (NULL, NULL, NULL);
    EhHost *host = load (json);
    g_assert_cmpstr (eh_host_get_name (host), ==, "Test");
    g_assert_cmpfloat (eh_host_get_fps (host), ==, 30.0);
    g_assert_cmpuint (eh_host_get_n_params (host), ==, 0);
    g_assert_cmpfloat (eh_host_get_time_scale (host), ==, 1.0);
    eh_host_free (host);
}

static void
test_only_required_keys (void)
{
    EhHost *host = load ("{\"format\": 1, \"passes\": [{\"shader\": \"s.frag\", \"target\": \"screen\"}]}");
    g_assert_cmpuint (eh_host_get_n_params (host), ==, 0);
    g_assert_cmpfloat (eh_host_get_fps (host), >, 0.0);
    eh_host_free (host);
}

static void
test_parameters (void)
{
    g_autofree char *json = manifest ("[" FLOAT_PARAM ", " CHOICE_PARAM ", " SPEED_PARAM "]", NULL, NULL);
    EhHost *host = load (json);
    g_assert_cmpuint (eh_host_get_n_params (host), ==, 3);

    g_assert_cmpstr (eh_host_param_id (host, 0), ==, "x");
    g_assert_cmpstr (eh_host_param_label (host, 0), ==, "X");
    g_assert_false (eh_host_param_is_choice (host, 0));
    g_assert_cmpfloat (eh_host_param_min (host, 0), ==, 0.0);
    g_assert_cmpfloat (eh_host_param_max (host, 0), ==, 10.0);
    g_assert_cmpfloat (eh_host_param_step (host, 0), ==, 0.5);
    g_assert_cmpfloat (eh_host_param_value (host, 0), ==, 2.0);

    g_assert_true (eh_host_param_is_choice (host, 1));
    g_assert_cmpuint (eh_host_param_n_options (host, 1), ==, 2);
    g_assert_cmpuint (eh_host_param_choice (host, 1), ==, 1);      /* default "b" */
    g_assert_cmpstr (eh_host_param_option_id (host, 1, 0), ==, "a");
    g_assert_cmpstr (eh_host_param_option_label (host, 1, 1), ==, "Beta");

    /* a label falls back to the id */
    g_assert_cmpstr (eh_host_param_label (host, 2), ==, "speed");
    g_assert_cmpfloat (eh_host_get_time_scale (host), ==, 0.5);
    eh_host_free (host);
}

static void
test_set (void)
{
    g_autofree char *json = manifest ("[" FLOAT_PARAM ", " CHOICE_PARAM ", " SPEED_PARAM "]", NULL, NULL);
    EhHost *host = load (json);

    g_assert_true (eh_host_set (host, "x", "7.5"));
    g_assert_cmpfloat (eh_host_param_value (host, 0), ==, 7.5);
    g_assert_true (eh_host_set (host, "x", "99"));               /* clamped to max */
    g_assert_cmpfloat (eh_host_param_value (host, 0), ==, 10.0);
    g_assert_true (eh_host_set (host, "x", "-3"));               /* clamped to min */
    g_assert_cmpfloat (eh_host_param_value (host, 0), ==, 0.0);
    g_assert_true (eh_host_set (host, "x", "4"));

    /* text that is not a plain finite number leaves the value alone */
    const char *bad[] = { "", "abc", "nan", "inf", "-inf", "1.5x", "1,5", "0x10", NULL };
    for (int i = 0; bad[i] != NULL; i++) {
        if (eh_host_set (host, "x", bad[i])) {
            g_test_message ("accepted \"%s\" as a number", bad[i]);
            g_test_fail ();
        }
        g_assert_cmpfloat (eh_host_param_value (host, 0), ==, 4.0);
    }

    g_assert_true (eh_host_set (host, "pal", "a"));
    g_assert_cmpuint (eh_host_param_choice (host, 1), ==, 0);
    g_assert_false (eh_host_set (host, "pal", "nope"));
    g_assert_false (eh_host_set (host, "pal", ""));
    g_assert_cmpuint (eh_host_param_choice (host, 1), ==, 0);

    g_assert_false (eh_host_set (host, "missing", "1"));

    g_assert_true (eh_host_set (host, "speed", "2"));
    g_assert_cmpfloat (eh_host_get_time_scale (host), ==, 2.0);
    eh_host_free (host);
}

/* ---------- the pack this repository ships ---------- */

static void
test_shipped_pack (void)
{
    const char *dir = g_getenv ("EH_PACK_DIR");
    if (dir == NULL) { g_test_skip ("EH_PACK_DIR is not set"); return; }

    char *error = NULL;
    EhHost *host = eh_host_load (dir, &error);
    if (host == NULL) g_test_message ("%s", error);
    g_assert_nonnull (host);

    g_assert_cmpstr (eh_host_get_name (host), ==, "Event Horizon");
    g_assert_cmpfloat (eh_host_get_fps (host), ==, 30.0);
    g_assert_cmpuint (eh_host_get_n_params (host), ==, 14);

    gboolean has_speed = FALSE;
    for (guint i = 0; i < eh_host_get_n_params (host); i++) {
        const char *id = eh_host_param_id (host, i);
        g_assert_cmpstr (eh_host_param_label (host, i), !=, id);    /* every control has a real label */
        if (eh_host_param_is_choice (host, i)) {
            g_assert_cmpuint (eh_host_param_n_options (host, i), >, 0);
            g_assert_cmpuint (eh_host_param_choice (host, i), <, eh_host_param_n_options (host, i));
        } else {
            g_assert_cmpfloat (eh_host_param_min (host, i), <, eh_host_param_max (host, i));
            g_assert_cmpfloat (eh_host_param_value (host, i), >=, eh_host_param_min (host, i));
            g_assert_cmpfloat (eh_host_param_value (host, i), <=, eh_host_param_max (host, i));
            g_assert_cmpfloat (eh_host_param_step (host, i), >, 0.0);
        }
        has_speed |= g_str_equal (id, "speed");
    }
    g_assert_true (has_speed);

    /* the default palette is listed first */
    g_assert_cmpstr (eh_host_param_id (host, 0), ==, "palette");
    g_assert_cmpuint (eh_host_param_choice (host, 0), ==, 0);
    g_assert_cmpstr (eh_host_param_option_id (host, 0, 0), ==, "mono");
    eh_host_free (host);
}

/* ---------- broken packs ---------- */

static void
test_missing_or_unreadable (void)
{
    char *error = NULL;
    g_assert_null (eh_host_load ("/nonexistent/eh-pack", &error));
    g_assert_nonnull (error);
    g_free (error);
    g_assert_null (eh_host_load ("/nonexistent/eh-pack", NULL));   /* error is optional */

    rejects ("empty file", "");
    rejects ("not JSON", "this is not json");
    rejects ("truncated JSON", "{\"format\": 1, \"passes\": [");
    rejects ("root is an array", "[1, 2, 3]");
    rejects ("root is a number", "7");
    rejects ("root is null", "null");
}

static void
test_top_level (void)
{
    rejects ("no format", "{\"passes\": [{\"shader\": \"s.frag\", \"target\": \"screen\"}]}");
    rejects ("format 2", "{\"format\": 2, \"passes\": [{\"shader\": \"s.frag\", \"target\": \"screen\"}]}");
    rejects ("format is text", "{\"format\": \"1\", \"passes\": [{\"shader\": \"s.frag\", \"target\": \"screen\"}]}");
    rejects ("no passes", "{\"format\": 1, \"buffers\": []}");
    rejects ("name is a number", "{\"format\": 1, \"name\": 5, \"passes\": [{\"shader\": \"s.frag\", \"target\": \"screen\"}]}");
    rejects ("fps is text", "{\"format\": 1, \"fps\": \"fast\", \"passes\": [{\"shader\": \"s.frag\", \"target\": \"screen\"}]}");
    rejects ("fps is zero", "{\"format\": 1, \"fps\": 0, \"passes\": [{\"shader\": \"s.frag\", \"target\": \"screen\"}]}");
    rejects ("scale is text", "{\"format\": 1, \"scale\": \"half\", \"passes\": [{\"shader\": \"s.frag\", \"target\": \"screen\"}]}");
    rejects ("scale is negative", "{\"format\": 1, \"scale\": -1, \"passes\": [{\"shader\": \"s.frag\", \"target\": \"screen\"}]}");
    rejects ("parameters is a number", "{\"format\": 1, \"parameters\": 5, \"passes\": [{\"shader\": \"s.frag\", \"target\": \"screen\"}]}");
    rejects ("buffers is an object", "{\"format\": 1, \"buffers\": {}, \"passes\": [{\"shader\": \"s.frag\", \"target\": \"screen\"}]}");
    rejects ("passes is an object", "{\"format\": 1, \"passes\": {}}");
    rejects ("passes is empty", "{\"format\": 1, \"passes\": []}");
}

static void
test_bad_parameters (void)
{
    rejects_parts ("parameter is a number", "[5]", NULL, NULL);
    rejects_parts ("parameter is null", "[null]", NULL, NULL);
    rejects_parts ("no id", "[{\"type\": \"float\", \"default\": 1}]", NULL, NULL);
    rejects_parts ("empty id", "[{\"id\": \"\", \"type\": \"float\", \"default\": 1}]", NULL, NULL);
    rejects_parts ("id is a number", "[{\"id\": 3, \"type\": \"float\", \"default\": 1}]", NULL, NULL);
    rejects_parts ("duplicate id", "[" FLOAT_PARAM ", " FLOAT_PARAM "]", NULL, NULL);
    rejects_parts ("unknown type", "[{\"id\": \"x\", \"type\": \"colour\", \"default\": 1}]", NULL, NULL);
    rejects_parts ("type is a number", "[{\"id\": \"x\", \"type\": 1, \"default\": 1}]", NULL, NULL);
    rejects_parts ("label is a number", "[{\"id\": \"x\", \"label\": 4, \"type\": \"float\", \"default\": 1}]", NULL, NULL);
    rejects_parts ("uniform is a number", "[{\"id\": \"x\", \"type\": \"float\", \"default\": 1, \"uniform\": 9}]", NULL, NULL);

    rejects_parts ("float without default", "[{\"id\": \"x\", \"type\": \"float\", \"min\": 0, \"max\": 1}]", NULL, NULL);
    rejects_parts ("float default is text", "[{\"id\": \"x\", \"type\": \"float\", \"default\": \"1\"}]", NULL, NULL);
    rejects_parts ("float default is an array", "[{\"id\": \"x\", \"type\": \"float\", \"default\": [1]}]", NULL, NULL);
    rejects_parts ("min is text", "[{\"id\": \"x\", \"type\": \"float\", \"min\": \"0\", \"max\": 1, \"default\": 0.5}]", NULL, NULL);
    rejects_parts ("min above max", "[{\"id\": \"x\", \"type\": \"float\", \"min\": 5, \"max\": 1, \"default\": 2}]", NULL, NULL);
    rejects_parts ("default above max", "[{\"id\": \"x\", \"type\": \"float\", \"min\": 0, \"max\": 1, \"default\": 2}]", NULL, NULL);
    rejects_parts ("default below min", "[{\"id\": \"x\", \"type\": \"float\", \"min\": 0, \"max\": 1, \"default\": -2}]", NULL, NULL);
    rejects_parts ("step is zero", "[{\"id\": \"x\", \"type\": \"float\", \"min\": 0, \"max\": 1, \"step\": 0, \"default\": 0.5}]", NULL, NULL);
    rejects_parts ("step is negative", "[{\"id\": \"x\", \"type\": \"float\", \"min\": 0, \"max\": 1, \"step\": -1, \"default\": 0.5}]", NULL, NULL);

    rejects_parts ("choice without options", "[{\"id\": \"p\", \"type\": \"choice\", \"default\": \"a\"}]", NULL, NULL);
    rejects_parts ("choice with empty options", "[{\"id\": \"p\", \"type\": \"choice\", \"default\": \"a\", \"options\": []}]", NULL, NULL);
    rejects_parts ("options is an object", "[{\"id\": \"p\", \"type\": \"choice\", \"default\": \"a\", \"options\": {}}]", NULL, NULL);
    rejects_parts ("option is a number", "[{\"id\": \"p\", \"type\": \"choice\", \"default\": \"a\", \"options\": [3]}]", NULL, NULL);
    rejects_parts ("option without id", "[{\"id\": \"p\", \"type\": \"choice\", \"default\": \"a\", \"options\": [{\"label\": \"A\"}]}]", NULL, NULL);
    rejects_parts ("duplicate option id", "[{\"id\": \"p\", \"type\": \"choice\", \"default\": \"a\", \"options\": [{\"id\": \"a\"}, {\"id\": \"a\"}]}]", NULL, NULL);
    rejects_parts ("default is not an option", "[{\"id\": \"p\", \"type\": \"choice\", \"default\": \"z\", \"options\": [{\"id\": \"a\"}]}]", NULL, NULL);
    rejects_parts ("choice default is a number", "[{\"id\": \"p\", \"type\": \"choice\", \"default\": 0, \"options\": [{\"id\": \"a\"}]}]", NULL, NULL);
    rejects_parts ("choice without default", "[{\"id\": \"p\", \"type\": \"choice\", \"options\": [{\"id\": \"a\"}]}]", NULL, NULL);

    rejects_parts ("option uniforms is text", "[{\"id\": \"p\", \"type\": \"choice\", \"default\": \"a\", \"options\": [{\"id\": \"a\", \"uniforms\": \"x\"}]}]", NULL, NULL);
    rejects_parts ("uniform value is text", "[{\"id\": \"p\", \"type\": \"choice\", \"default\": \"a\", \"options\": [{\"id\": \"a\", \"uniforms\": {\"u\": \"red\"}}]}]", NULL, NULL);
    rejects_parts ("uniform vector of five", "[{\"id\": \"p\", \"type\": \"choice\", \"default\": \"a\", \"options\": [{\"id\": \"a\", \"uniforms\": {\"u\": [1, 2, 3, 4, 5]}}]}]", NULL, NULL);
    rejects_parts ("uniform vector is empty", "[{\"id\": \"p\", \"type\": \"choice\", \"default\": \"a\", \"options\": [{\"id\": \"a\", \"uniforms\": {\"u\": []}}]}]", NULL, NULL);
    rejects_parts ("uniform vector holds text", "[{\"id\": \"p\", \"type\": \"choice\", \"default\": \"a\", \"options\": [{\"id\": \"a\", \"uniforms\": {\"u\": [1, \"x\", 3]}}]}]", NULL, NULL);
    rejects_parts ("uniform value is an object", "[{\"id\": \"p\", \"type\": \"choice\", \"default\": \"a\", \"options\": [{\"id\": \"a\", \"uniforms\": {\"u\": {}}}]}]", NULL, NULL);
}

static void
test_bad_buffers (void)
{
    rejects_parts ("buffer is a number", NULL, "[1]", NULL);
    rejects_parts ("buffer without id", NULL, "[{\"scale\": 1}]", NULL);
    rejects_parts ("buffer id is a number", NULL, "[{\"id\": 1}]", NULL);
    rejects_parts ("buffer named screen", NULL, "[{\"id\": \"screen\"}]", "[{\"shader\": \"s.frag\", \"target\": \"screen\"}]");
    rejects_parts ("duplicate buffer id", NULL, "[{\"id\": \"a\"}, {\"id\": \"a\"}]", NULL);
    rejects_parts ("scale is text", NULL, "[{\"id\": \"a\", \"scale\": \"big\"}]", NULL);
    rejects_parts ("scale is zero", NULL, "[{\"id\": \"a\", \"scale\": 0}]", NULL);
    rejects_parts ("scale is negative", NULL, "[{\"id\": \"a\", \"scale\": -0.5}]", NULL);
    rejects_parts ("scale is enormous", NULL, "[{\"id\": \"a\", \"scale\": 1000}]", NULL);
    rejects_parts ("unknown format", NULL, "[{\"id\": \"a\", \"format\": \"rgb565\"}]", NULL);
    rejects_parts ("format is a number", NULL, "[{\"id\": \"a\", \"format\": 16}]", NULL);
}

static void
test_bad_passes (void)
{
    rejects_parts ("pass is a number", NULL, NULL, "[1]");
    rejects_parts ("no screen pass", NULL, NULL, "[{\"shader\": \"s.frag\", \"target\": \"a\"}]");
    rejects_parts ("pass without shader", NULL, NULL, "[{\"target\": \"screen\"}]");
    rejects_parts ("pass without target", NULL, NULL, "[{\"shader\": \"s.frag\"}]");
    rejects_parts ("shader is a number", NULL, NULL, "[{\"shader\": 1, \"target\": \"screen\"}]");
    rejects_parts ("target is a number", NULL, NULL, "[{\"shader\": \"s.frag\", \"target\": 0}]");
    rejects_parts ("unknown target", NULL, NULL, "[{\"shader\": \"s.frag\", \"target\": \"nope\"}, {\"shader\": \"s.frag\", \"target\": \"screen\"}]");
    rejects_parts ("unknown input", NULL, NULL, "[{\"shader\": \"s.frag\", \"target\": \"screen\", \"inputs\": {\"uTex\": \"nope\"}}]");
    rejects_parts ("reads its own target", NULL, NULL, "[{\"shader\": \"s.frag\", \"target\": \"a\", \"inputs\": {\"uTex\": \"a\"}}, {\"shader\": \"s.frag\", \"target\": \"screen\"}]");
    rejects_parts ("inputs is an array", NULL, NULL, "[{\"shader\": \"s.frag\", \"target\": \"screen\", \"inputs\": [\"a\"]}]");
    rejects_parts ("input value is a number", NULL, NULL, "[{\"shader\": \"s.frag\", \"target\": \"screen\", \"inputs\": {\"uTex\": 0}}]");
    rejects_parts ("pass uniforms is an array", NULL, NULL, "[{\"shader\": \"s.frag\", \"target\": \"screen\", \"uniforms\": [1]}]");
    rejects_parts ("pass uniform is text", NULL, NULL, "[{\"shader\": \"s.frag\", \"target\": \"screen\", \"uniforms\": {\"u\": \"x\"}}]");
    rejects_parts ("unknown blend", NULL, NULL, "[{\"shader\": \"s.frag\", \"target\": \"screen\", \"blend\": \"multiply\"}]");
    rejects_parts ("blend is a number", NULL, NULL, "[{\"shader\": \"s.frag\", \"target\": \"screen\", \"blend\": 1}]");

    rejects_parts ("missing shader file", NULL, NULL, "[{\"shader\": \"gone.frag\", \"target\": \"screen\"}]");
    rejects_parts ("empty shader path", NULL, NULL, "[{\"shader\": \"\", \"target\": \"screen\"}]");
    rejects_parts ("absolute shader path", NULL, NULL, "[{\"shader\": \"/etc/hostname\", \"target\": \"screen\"}]");
    rejects_parts ("shader path climbs out", NULL, NULL, "[{\"shader\": \"../wallpaper.json\", \"target\": \"screen\"}]");
    rejects_parts ("shader path climbs out, nested", NULL, NULL, "[{\"shader\": \"a/../../x.frag\", \"target\": \"screen\"}]");
}

static void
test_too_many_inputs (void)
{
    /* more samplers than a pass can bind */
    GString *buffers = g_string_new ("[");
    GString *inputs = g_string_new ("{");
    for (int i = 0; i < 40; i++) {
        g_string_append_printf (buffers, "%s{\"id\": \"b%d\"}", i ? ", " : "", i);
        g_string_append_printf (inputs, "%s\"u%d\": \"b%d\"", i ? ", " : "", i, i);
    }
    g_string_append (buffers, "]");
    g_string_append (inputs, "}");
    g_autofree char *passes = g_strdup_printf ("[{\"shader\": \"s.frag\", \"target\": \"screen\", \"inputs\": %s}]", inputs->str);
    rejects_parts ("forty inputs on one pass", NULL, buffers->str, passes);
    g_string_free (buffers, TRUE);
    g_string_free (inputs, TRUE);
}

int
main (int argc, char **argv)
{
    g_test_init (&argc, &argv, NULL);
    g_test_add_func ("/pack/minimal", test_minimal);
    g_test_add_func ("/pack/only-required-keys", test_only_required_keys);
    g_test_add_func ("/pack/parameters", test_parameters);
    g_test_add_func ("/pack/set", test_set);
    g_test_add_func ("/pack/shipped", test_shipped_pack);
    g_test_add_func ("/broken/missing-or-unreadable", test_missing_or_unreadable);
    g_test_add_func ("/broken/top-level", test_top_level);
    g_test_add_func ("/broken/parameters", test_bad_parameters);
    g_test_add_func ("/broken/buffers", test_bad_buffers);
    g_test_add_func ("/broken/passes", test_bad_passes);
    g_test_add_func ("/broken/too-many-inputs", test_too_many_inputs);
    return g_test_run ();
}
