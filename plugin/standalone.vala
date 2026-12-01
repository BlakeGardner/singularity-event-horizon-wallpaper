// Runs the same wallpaper windows outside the shell, as an ordinary program.
// Useful for trying a pack without loading anything into the shell process.
//
//   event-horizon-wallpaper [PACK_DIR] [--seconds N]

int main(string[] args) {
    string? pack = null;
    int seconds = 0;
    for (int i = 1; i < args.length; i++) {
        if (args[i] == "--seconds" && i + 1 < args.length) seconds = int.parse(args[++i]);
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
        // Report once the first frames have had a chance to draw.
        Timeout.add(1500, () => {
            string? error = wallpapers.first_error();
            if (error != null) {
                printerr("event-horizon: %s\n", error);
                status = 1;
                app.quit();
            } else {
                print("event-horizon: running %s\n", pack);
            }
            return Source.REMOVE;
        });
        if (seconds > 0) Timeout.add_seconds(seconds, () => { wallpapers.close(); app.quit(); return Source.REMOVE; });
    });
    app.run(null);
    return status;
}
