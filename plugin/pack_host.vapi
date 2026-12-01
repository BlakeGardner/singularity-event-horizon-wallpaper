[Compact]
[CCode (cname = "EhHost", free_function = "eh_host_free", lower_case_cprefix = "eh_host_", cheader_filename = "pack_host.h")]
public class EhHost {
    public static EhHost? load (string pack_dir, out string? error);
    public unowned string get_name ();
    public double get_fps ();
    public double get_time_scale ();
    public bool set (string id, string value);
    public uint get_n_params ();
    public unowned string param_id (uint i);
    public unowned string param_label (uint i);
    public bool param_is_choice (uint i);
    public double param_min (uint i);
    public double param_max (uint i);
    public double param_step (uint i);
    public double param_value (uint i);
    public uint param_choice (uint i);
    public uint param_n_options (uint i);
    public unowned string param_option_id (uint i, uint j);
    public unowned string param_option_label (uint i, uint j);
    public bool realize (out string? error);
    public void unrealize ();
    public void render (double time, int width, int height);
}
