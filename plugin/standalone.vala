// Runs the same wallpaper windows outside the shell, as an ordinary program.
// Useful for trying a pack without loading anything into the shell process.
//
//   event-horizon-wallpaper [PACK_DIR] [--seconds N] [--settings] [--set ID=VALUE]...
//
// --settings also opens the parameter controls in an ordinary window.
// --set changes a saved parameter, exactly as moving its control would.

int main(string[] args) {
    string? pack = null;
    int seconds = 0;
    bool show_settings = false;
    string[] sets = {};
    for (int i = 1; i < args.length; i++) {
        if (args[i] == "--seconds" && i + 1 < args.length) seconds = int.parse(args[++i]);
        else if (args[i] == "--settings") show_settings = true;
        else if (args[i] == "--set" && i + 1 < args.length) sets += args[++i];
        else pack = args[i];
    }
    if (pack == null) {
        string tried;
        pack = EventHorizon.find_pack(out tried);
        if (pack == null) {
            printerr("No shader pack found. Pass a folder, or put one in:\n%s\n", tried);
            return 1;
        }
    }

    var app = new Gtk.Application("dev.eventhorizon.Wallpaper", ApplicationFlags.NON_UNIQUE);
    int status = 0;
    app.activate.connect(() => {
        app.hold();
        var wallpapers = new EventHorizon.WallpaperSet(pack);
        wallpapers.ref();   // lives as long as the app
        foreach (unowned string pair in sets) {
            string[] kv = pair.split("=", 2);
            if (kv.length == 2) EventHorizon.Settings.get_default().set_value(kv[0], kv[1]);
        }
        if (show_settings) {
            var window = new Gtk.ApplicationWindow(app);
            window.title = "Event Horizon";
            window.set_default_size(420, -1);
            window.set_child(EventHorizon.build_settings_widget(pack));
            window.close_request.connect(() => { wallpapers.close(); app.quit(); return false; });
            window.present();
        }
        // Report once the first frames have had a chance to draw.
        Timeout.add(1500, () => {
            string? error = wallpapers.first_error();
            if (error != null) {
                printerr("event-horizon: %s\n", error);
                status = 1;
                app.quit();
            } else {
                var pause = EventHorizon.PauseMonitor.get_default();
                print("event-horizon: running %s (%s)\n", pack,
                      pause.paused ? "paused: " + pause.reason : "animating");
            }
            return Source.REMOVE;
        });
        if (seconds > 0) Timeout.add_seconds(seconds, () => { wallpapers.close(); app.quit(); return Source.REMOVE; });
    });
    app.run(null);
    return status;
}
