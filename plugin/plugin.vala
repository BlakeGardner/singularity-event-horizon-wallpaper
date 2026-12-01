// Singularity shell plugin: shows the Event Horizon shader pack as an
// animated wallpaper. The shell has no wallpaper hook for plugins yet, so this
// opens its own background-layer windows next to the shell's.

[ModuleInit]
public void peas_register_types(TypeModule module) {
    var objmodule = module as Peas.ObjectModule;
    objmodule.register_extension_type(typeof(Singularity.Plugin), typeof(EventHorizonPlugin));
}

public class EventHorizonPlugin : Object, Singularity.Plugin {
    private EventHorizon.WallpaperSet? wallpapers;
    private string status = "";
    private string? pack_dir;

    public void activate(Singularity.PluginContext context) {
        string tried;
        string? pack = EventHorizon.find_pack(out tried);
        if (pack == null) {
            status = "No shader pack found. Looked in:\n" + tried;
            warning("event-horizon: %s", status);
            return;
        }
        pack_dir = pack;
        wallpapers = new EventHorizon.WallpaperSet(pack);
        status = "Pack: " + pack;
    }

    public void deactivate() {
        if (wallpapers != null) wallpapers.close();
        wallpapers = null;
    }

    public Gtk.Widget? get_settings_widget() {
        string text = status;
        string? error = wallpapers != null ? wallpapers.first_error() : null;
        if (error != null) text += "\n\n" + error;
        var pause = EventHorizon.PauseMonitor.get_default();
        text += pause.paused ? "\n\nPaused: " + pause.reason + "." : "\n\nAnimating.";
        var label = new Gtk.Label(text);
        label.wrap = true;
        label.selectable = true;
        label.xalign = 0;
        label.add_css_class("dim-label");
        label.margin_start = label.margin_end = label.margin_bottom = 12;

        var box = new Gtk.Box(Gtk.Orientation.VERTICAL, 0);
        if (pack_dir != null) box.append(EventHorizon.build_settings_widget(pack_dir));
        else label.margin_top = 12;
        box.append(label);
        return box;
    }
}
