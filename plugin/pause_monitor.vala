// Decides when the wallpaper should stop animating and hold its last frame.
//
// Reduced motion always pauses it, and so does power-saver mode. Running on
// battery pauses it too unless the user switched that off in the settings. It does
// not need to watch for a locked session, a screen that is off, or a
// fullscreen window on top: in those cases the compositor stops asking the
// window for frames, and GTK then draws nothing.

namespace EventHorizon {

    public class PauseMonitor : Object {
        private static PauseMonitor? instance = null;
        public static PauseMonitor get_default() {
            if (instance == null) instance = new PauseMonitor();
            return instance;
        }

        /** True while the animation should be stopped. */
        public bool paused { get; private set; default = false; }
        /** Why, in words for the settings page; empty while running. */
        public string reason { get; private set; default = ""; }

        private Gtk.Settings? gtk_settings;
        private GLib.Settings? desktop_settings;
        private PowerProfileMonitor power;
        private DBusProxy? upower;
        private Settings settings = Settings.get_default();

        private PauseMonitor() {
            gtk_settings = Gtk.Settings.get_default();
            if (gtk_settings != null) gtk_settings.notify["gtk-enable-animations"].connect(update);

            // Singularity's own "Reduce motion" switch, when running under it.
            var source = SettingsSchemaSource.get_default();
            var schema = source != null ? source.lookup("dev.sinty.desktop", true) : null;
            if (schema != null && schema.has_key("reduce-motion")) {
                desktop_settings = new GLib.Settings("dev.sinty.desktop");
                desktop_settings.changed["reduce-motion"].connect(update);
            }

            settings.notify["pause-on-battery"].connect(update);

            power = PowerProfileMonitor.dup_default();
            power.notify["power-saver-enabled"].connect(update);

            connect_upower.begin();
            update();
        }

        private async void connect_upower() {
            try {
                upower = yield new DBusProxy.for_bus(BusType.SYSTEM, DBusProxyFlags.NONE, null,
                    "org.freedesktop.UPower", "/org/freedesktop/UPower", "org.freedesktop.UPower", null);
                upower.g_properties_changed.connect(() => update());
                update();
            } catch (Error e) {
                debug("event-horizon: no UPower, battery state unknown: %s", e.message);
            }
        }

        private bool on_battery() {
            // EVENT_HORIZON_FAKE_BATTERY=1 pretends, for trying this on a desktop.
            if (Environment.get_variable("EVENT_HORIZON_FAKE_BATTERY") != null) return true;
            if (upower == null) return false;
            Variant? v = upower.get_cached_property("OnBattery");
            return v != null && v.is_of_type(VariantType.BOOLEAN) && v.get_boolean();
        }

        private void update() {
            string why = "";
            // EVENT_HORIZON_NO_PAUSE=1 keeps it animating regardless, for testing.
            if (Environment.get_variable("EVENT_HORIZON_NO_PAUSE") == null) {
                why = pause_reason(PauseFacts() {
                    animations_enabled = gtk_settings == null || gtk_settings.gtk_enable_animations,
                    reduce_motion = desktop_settings != null && desktop_settings.get_boolean("reduce-motion"),
                    power_saver = power.power_saver_enabled,
                    on_battery = on_battery(),
                    pause_on_battery = settings.pause_on_battery
                });
            }

            if (why != reason) reason = why;
            if (paused != (why != "")) paused = why != "";
        }
    }
}
