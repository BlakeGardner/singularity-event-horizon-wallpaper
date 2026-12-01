// The pause decision on its own, with no system state, so it can be tested.

namespace EventHorizon {

    /** Everything the decision depends on. */
    public struct PauseFacts {
        /** GTK's animation setting; false means the user turned animations off. */
        public bool animations_enabled;
        /** Singularity's "Reduce motion" switch. */
        public bool reduce_motion;
        public bool power_saver;
        public bool on_battery;
        /** The plugin's own "Pause on battery" setting. */
        public bool pause_on_battery;
    }

    /**
     * Why the wallpaper should hold still, in words for the settings page, or
     * "" when it should animate.
     *
     * Reduced motion comes first and nothing overrides it: it is an
     * accessibility setting. Power saver always pauses too. Battery pauses
     * only while the user leaves "Pause on battery" on.
     */
    public string pause_reason(PauseFacts facts) {
        if (!facts.animations_enabled) return "animations are turned off";
        if (facts.reduce_motion) return "Reduce motion is on";
        if (facts.power_saver) return "power saver is on";
        if (facts.on_battery && facts.pause_on_battery) return "running on battery";
        return "";
    }
}
