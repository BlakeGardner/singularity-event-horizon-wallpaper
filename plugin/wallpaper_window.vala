// One background-layer window per monitor, showing a shader pack in a GLArea.
// Shared by the shell plugin (plugin.vala) and the standalone test (standalone.vala).

namespace EventHorizon {

    /** Where the pack is looked for, in order. Returns null if none has a wallpaper.json. */
    public string? find_pack(out string tried) {
        var dirs = new GenericArray<string>();
        string? env = Environment.get_variable("EVENT_HORIZON_PACK");
        if (env != null && env != "") dirs.add(env);
        dirs.add(Path.build_filename(Environment.get_user_data_dir(), "singularity", "plugins", "event-horizon", "pack"));
        foreach (unowned string d in Environment.get_system_data_dirs())
            dirs.add(Path.build_filename(d, "singularity", "plugins", "event-horizon", "pack"));
        tried = string.joinv("\n", dirs.data);
        foreach (unowned string d in dirs.data)
            if (FileUtils.test(Path.build_filename(d, "wallpaper.json"), FileTest.IS_REGULAR)) return d;
        return null;
    }

    public class WallpaperWindow : Gtk.Window {
        // One animation clock for every monitor, so they stay in step. It only
        // advances while frames are drawn, so a pause never makes it jump.
        private static double clock_seconds = 0;
        private static int64 clock_last = 0;
        private static Gtk.CssProvider? css = null;

        private static double advance_clock(double time_scale, bool paused) {
            int64 now = get_monotonic_time();
            if (clock_last != 0 && !paused)
                clock_seconds += double.min((now - clock_last) / 1000000.0, 0.1) * time_scale;
            clock_last = now;
            return clock_seconds;
        }

        private Gtk.GLArea area;
        private EhHost? host;
        private uint timer = 0;
        private int pixel_w = 0;
        private int pixel_h = 0;
        private PauseMonitor pause = PauseMonitor.get_default();
        private ulong pause_handler = 0;
        private ulong settings_handler = 0;
        private uint frames = 0;
        private uint debug_timer = 0;

        /** Set when the pack could not be loaded or its shaders did not compile. */
        public string? error { get; private set; }

        public WallpaperWindow(Gdk.Monitor monitor, string pack_dir) {
            // An opaque black backdrop tells the compositor nothing shows through,
            // so it can skip drawing (and asking frames from) whatever is below.
            if (css == null) {
                css = new Gtk.CssProvider();
                css.load_from_string("window.event-horizon-wallpaper { background: black; }");
                Gtk.StyleContext.add_provider_for_display(Gdk.Display.get_default(), css,
                    Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION);
            }
            add_css_class("event-horizon-wallpaper");

            GtkLayerShell.init_for_window(this);
            GtkLayerShell.set_namespace(this, "event-horizon-wallpaper");
            GtkLayerShell.set_monitor(this, monitor);
            GtkLayerShell.set_layer(this, GtkLayerShell.Layer.BACKGROUND);
            GtkLayerShell.set_keyboard_mode(this, GtkLayerShell.KeyboardMode.NONE);
            GtkLayerShell.set_anchor(this, GtkLayerShell.Edge.TOP, true);
            GtkLayerShell.set_anchor(this, GtkLayerShell.Edge.BOTTOM, true);
            GtkLayerShell.set_anchor(this, GtkLayerShell.Edge.LEFT, true);
            GtkLayerShell.set_anchor(this, GtkLayerShell.Edge.RIGHT, true);
            GtkLayerShell.set_exclusive_zone(this, -1);
            decorated = false;
            focusable = false;

            string? load_error;
            host = EhHost.load(pack_dir, out load_error);
            if (host == null) {
                error = load_error;
                warning("event-horizon: %s", load_error);
            }

            if (host != null) {
                var settings = Settings.get_default();
                settings.apply_to(host);
                settings_handler = settings.changed.connect((id, value) => {
                    // A reset (null) follows explicit default values, so only those matter.
                    if (value == null || host == null || !host.set(id, value)) return;
                    area.queue_render();     // show it even while paused
                });
            }

            area = new Gtk.GLArea();
            area.auto_render = false;     // we pace the frames ourselves
            area.can_target = false;
            area.focusable = false;
            area.realize.connect(on_area_realize);
            area.unrealize.connect(on_area_unrealize);
            area.resize.connect((w, h) => { pixel_w = w; pixel_h = h; });
            area.render.connect(on_render);
            set_child(area);

            // Let every click fall through to whatever is underneath (the
            // shell's own desktop window), wherever the compositor stacks us.
            ((Gtk.Widget) this).realize.connect_after(pass_clicks_through);
            map.connect_after(() => {
                pass_clicks_through();
                area.queue_render();      // always one frame, so a paused wallpaper is not blank
                start_timer();
            });
            unmap.connect(stop_timer);
            pause_handler = pause.notify["paused"].connect(() => {
                if (pause.paused) stop_timer();
                else if (get_mapped()) start_timer();
            });

            // EVENT_HORIZON_DEBUG=1 prints how many frames were really drawn.
            if (Environment.get_variable("EVENT_HORIZON_DEBUG") != null) {
                debug_timer = Timeout.add_seconds(2, () => {
                    print("event-horizon: %s %u frames in 2s%s\n", monitor.get_connector() ?? "?", frames,
                          pause.paused ? " (paused: " + pause.reason + ")" : "");
                    frames = 0;
                    return Source.CONTINUE;
                });
            }
        }

        private void pass_clicks_through() {
            var surface = get_surface();
            if (surface != null) surface.set_input_region(new Cairo.Region());
        }

        private void on_area_realize() {
            area.make_current();
            if (area.get_error() != null) {
                error = area.get_error().message;
                warning("event-horizon: no GL context: %s", error);
                return;
            }
            if (host == null) return;
            string? gl_error;
            if (!host.realize(out gl_error)) {
                error = gl_error;
                warning("event-horizon: %s", gl_error);
            }
        }

        private void on_area_unrealize() {
            area.make_current();
            if (area.get_error() == null && host != null) host.unrealize();
        }

        private bool on_render(Gdk.GLContext context) {
            if (host == null || error != null) return false;
            host.render(advance_clock(host.get_time_scale(), pause.paused), pixel_w, pixel_h);
            frames++;
            return true;
        }

        private void start_timer() {
            if (timer != 0 || host == null || pause.paused) return;
            timer = Timeout.add((uint) (1000.0 / host.get_fps()), () => {
                area.queue_render();
                return Source.CONTINUE;
            });
        }

        private void stop_timer() {
            if (timer != 0) Source.remove(timer);
            timer = 0;
        }

        public override void dispose() {
            stop_timer();
            if (pause_handler != 0) pause.disconnect(pause_handler);
            pause_handler = 0;
            if (settings_handler != 0) Settings.get_default().disconnect(settings_handler);
            settings_handler = 0;
            if (debug_timer != 0) Source.remove(debug_timer);
            debug_timer = 0;
            base.dispose();
        }
    }

    /** Owns one WallpaperWindow per monitor and follows monitor hot-plug. */
    public class WallpaperSet : Object {
        private GenericArray<WallpaperWindow> windows = new GenericArray<WallpaperWindow>();
        private ListModel? monitors;
        private ulong monitors_handler = 0;
        private uint rebuild_source = 0;
        private string pack_dir;

        public WallpaperSet(string pack_dir) {
            this.pack_dir = pack_dir;
            var display = Gdk.Display.get_default();
            if (display == null) return;
            monitors = display.get_monitors();
            // On hot-plug the shell re-creates its own background windows a moment
            // later; wait so ours are mapped after them and stay on top.
            monitors_handler = monitors.items_changed.connect(() => {
                if (rebuild_source != 0) return;
                rebuild_source = Timeout.add(500, () => { rebuild_source = 0; rebuild(); return Source.REMOVE; });
            });
            rebuild();
        }

        /** The first error any window hit, or null when all is well. */
        public string? first_error() {
            foreach (var w in windows.data) if (w.error != null) return w.error;
            return null;
        }

        private void rebuild() {
            clear();
            for (uint i = 0; i < monitors.get_n_items(); i++) {
                var window = new WallpaperWindow((Gdk.Monitor) monitors.get_item(i), pack_dir);
                window.present();
                windows.add(window);
            }
        }

        private void clear() {
            foreach (var w in windows.data) w.destroy();
            windows.remove_range(0, windows.length);
        }

        public void close() {
            if (monitors != null && monitors_handler != 0) monitors.disconnect(monitors_handler);
            monitors_handler = 0;
            if (rebuild_source != 0) Source.remove(rebuild_source);
            rebuild_source = 0;
            clear();
        }
    }
}
