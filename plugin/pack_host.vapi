[Compact]
[CCode (cname = "EhHost", free_function = "eh_host_free", lower_case_cprefix = "eh_host_", cheader_filename = "pack_host.h")]
public class EhHost {
    public static EhHost? load (string pack_dir, out string? error);
    public unowned string get_name ();
    public double get_fps ();
    public double get_time_scale ();
    public bool set (string id, string value);
    public bool realize (out string? error);
    public void unrealize ();
    public void render (double time, int width, int height);
}
