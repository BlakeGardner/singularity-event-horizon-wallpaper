// The user's parameter values, saved between sessions, and the widget that edits them.
//
// Values live in ~/.config/event-horizon/settings.ini as text, keyed by the
// manifest's parameter ids. Every wallpaper window listens for changes, so a
// slider moves the live wallpaper on all monitors at once.

namespace EventHorizon {

    public class Settings : Object {
        private const string GROUP = "parameters";
        private const string BEHAVIOUR = "behaviour";

        private static Settings? instance = null;
        public static Settings get_default() {
            if (instance == null) instance = new Settings();
            return instance;
        }

        /** A value changed (or, with value == null, was reset to the pack default). */
        public signal void changed(string id, string? value);

        private KeyFile file = new KeyFile();
        private string path;
        private uint save_source = 0;

        private Settings() {
            path = Path.build_filename(Environment.get_user_config_dir(), "event-horizon", "settings.ini");
            try {
                file.load_from_file(path, KeyFileFlags.NONE);
            } catch (Error e) {
                // no file yet: every parameter is at the pack's default
            }
        }

        /**
         * Whether to stop animating while on battery. On unless switched off.
         * Not a pack parameter: it belongs to the host, and "Reset" leaves it alone.
         */
        public bool pause_on_battery {
            get {
                try {
                    return file.get_boolean(BEHAVIOUR, "pause_on_battery");
                } catch (Error e) {
                    return true;
                }
            }
            set {
                if (pause_on_battery == value) return;
                file.set_boolean(BEHAVIOUR, "pause_on_battery", value);
                notify_property("pause-on-battery");
                save_soon();
            }
        }

        public string? get_value(string id) {
            try {
                return file.get_string(GROUP, id);
            } catch (Error e) {
                return null;
            }
        }

        public void set_value(string id, string value) {
            if (get_value(id) == value) return;
            file.set_string(GROUP, id, value);
            changed(id, value);
            save_soon();
        }

        /** Forget every saved value. */
        public void reset() {
            string[] ids = {};
            try { ids = file.get_keys(GROUP); } catch (Error e) {}
            foreach (unowned string id in ids) {
                try { file.remove_key(GROUP, id); } catch (Error e) {}
                changed(id, null);
            }
            save_soon();
        }

        /** Apply every saved value to a freshly loaded host. */
        public void apply_to(EhHost host) {
            for (uint i = 0; i < host.get_n_params(); i++) {
                string? v = get_value(host.param_id(i));
                if (v != null) host.set(host.param_id(i), v);
            }
        }

        // Dragging a slider changes the value many times a second; write once it settles.
        private void save_soon() {
            if (save_source != 0) Source.remove(save_source);
            save_source = Timeout.add(400, () => {
                save_source = 0;
                try {
                    DirUtils.create_with_parents(Path.get_dirname(path), 0700);
                    file.save_to_file(path);
                } catch (Error e) {
                    warning("event-horizon: could not save %s: %s", path, e.message);
                }
                return Source.REMOVE;
            });
        }
    }

    /** Text form of a float parameter: locale-independent, trimmed to its step. */
    string format_value(double v) {
        char[] buf = new char[double.DTOSTR_BUF_SIZE];
        return v.format(buf, "%.4g").dup();
    }

    /**
     * Controls for every parameter the pack declares: a drop-down for each
     * choice, a slider for each number. Built from the manifest, so a
     * different pack gets its own controls with no change here.
     */
    public Gtk.Widget build_settings_widget(string pack_dir) {
        var box = new Gtk.Box(Gtk.Orientation.VERTICAL, 10);
        box.margin_top = box.margin_bottom = box.margin_start = box.margin_end = 12;

        string? load_error;
        EhHost? pack = EhHost.load(pack_dir, out load_error);
        if (pack == null) {
            var label = new Gtk.Label(load_error ?? "The pack could not be loaded.");
            label.wrap = true;
            label.xalign = 0;
            box.append(label);
            return box;
        }
        // Note the pack's own defaults for "Reset", then move to the saved values.
        uint n = pack.get_n_params();
        double[] default_values = new double[n];
        uint[] default_choices = new uint[n];
        for (uint i = 0; i < n; i++) {
            default_values[i] = pack.param_value(i);
            default_choices[i] = pack.param_choice(i);
        }
        var settings = Settings.get_default();
        settings.apply_to(pack);

        var grid = new Gtk.Grid();
        grid.column_spacing = 12;
        grid.row_spacing = 6;
        box.append(grid);

        // What "Reset" has to put each control back to.
        var resets = new GenericArray<ResetAction>();

        for (uint i = 0; i < n; i++) {
            string id = pack.param_id(i);
            var name = new Gtk.Label(pack.param_label(i));
            name.xalign = 0;
            grid.attach(name, 0, (int) i);

            if (pack.param_is_choice(i)) {
                string[] labels = {};
                string[] ids = {};
                for (uint j = 0; j < pack.param_n_options(i); j++) {
                    labels += pack.param_option_label(i, j);
                    ids += pack.param_option_id(i, j);
                }
                var drop = new Gtk.DropDown.from_strings(labels);
                drop.selected = pack.param_choice(i);
                drop.hexpand = true;
                drop.notify["selected"].connect(() => {
                    if (drop.selected < ids.length) settings.set_value(id, ids[drop.selected]);
                });
                grid.attach(drop, 1, (int) i, 2);

                uint default_choice = default_choices[i];
                resets.add(new ResetAction(() => { drop.selected = default_choice; }));
            } else {
                double step = pack.param_step(i) > 0 ? pack.param_step(i) : 0.01;
                var scale = new Gtk.Scale.with_range(Gtk.Orientation.HORIZONTAL, pack.param_min(i), pack.param_max(i), step);
                scale.draw_value = false;
                scale.hexpand = true;
                scale.set_size_request(180, -1);
                scale.set_value(pack.param_value(i));
                var readout = new Gtk.Label(format_value(pack.param_value(i)));
                readout.width_chars = 5;
                readout.xalign = 1;
                readout.add_css_class("dim-label");
                readout.add_css_class("numeric");
                scale.value_changed.connect(() => {
                    string text = format_value(scale.get_value());
                    readout.label = text;
                    settings.set_value(id, text);
                });
                grid.attach(scale, 1, (int) i);
                grid.attach(readout, 2, (int) i);

                double default_value = default_values[i];
                resets.add(new ResetAction(() => { scale.set_value(default_value); }));
            }
        }

        var battery_label = new Gtk.Label("Pause on battery");
        battery_label.xalign = 0;
        battery_label.hexpand = true;
        var battery_switch = new Gtk.Switch();
        battery_switch.valign = Gtk.Align.CENTER;
        battery_switch.active = settings.pause_on_battery;
        battery_switch.notify["active"].connect(() => { settings.pause_on_battery = battery_switch.active; });
        battery_switch.update_property(Gtk.AccessibleProperty.LABEL, "Pause on battery", -1);
        var battery_row = new Gtk.Box(Gtk.Orientation.HORIZONTAL, 12);
        battery_row.append(battery_label);
        battery_row.append(battery_switch);
        var battery_note = new Gtk.Label("Holds a still frame while on battery. Reduce motion and power saver always pause it.");
        battery_note.xalign = 0;
        battery_note.wrap = true;
        battery_note.add_css_class("dim-label");
        battery_note.add_css_class("caption");
        box.append(new Gtk.Separator(Gtk.Orientation.HORIZONTAL));
        box.append(battery_row);
        box.append(battery_note);
        box.append(new Gtk.Separator(Gtk.Orientation.HORIZONTAL));

        var reset = new Gtk.Button.with_label("Reset to defaults");
        reset.halign = Gtk.Align.START;
        reset.clicked.connect(() => {
            foreach (var action in resets.data) action.run();
            settings.reset();
        });
        box.append(reset);
        return box;
    }

    delegate void ResetFunc();
    class ResetAction {
        private ResetFunc func;
        public ResetAction(owned ResetFunc func) { this.func = (owned) func; }
        public void run() { func(); }
    }
}
