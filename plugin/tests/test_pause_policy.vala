// Tests for the pause decision. It has five yes/no inputs, so every one of the
// 32 combinations is checked against the rules, plus the wording and the
// order of precedence.

using EventHorizon;

PauseFacts facts(bool animations, bool reduce, bool saver, bool battery, bool pause_on_battery) {
    return PauseFacts() {
        animations_enabled = animations, reduce_motion = reduce, power_saver = saver,
        on_battery = battery, pause_on_battery = pause_on_battery
    };
}

// On mains, nothing unusual: the default desktop.
PauseFacts plugged_in() {
    return facts(true, false, false, false, true);
}

void test_animates_by_default() {
    assert(pause_reason(plugged_in()) == "");
    var f = plugged_in();
    f.pause_on_battery = false;      // the switch alone changes nothing on mains
    assert(pause_reason(f) == "");
}

void test_battery_follows_the_switch() {
    var f = plugged_in();
    f.on_battery = true;
    assert(pause_reason(f) == "running on battery");
    f.pause_on_battery = false;
    assert(pause_reason(f) == "");
}

void test_reduced_motion_always_wins() {
    // with the battery switch off and on battery, the case the switch exists for
    var f = facts(true, true, false, true, false);
    assert(pause_reason(f) == "Reduce motion is on");
    // GTK's own animation setting counts as reduced motion too
    f = facts(false, false, false, true, false);
    assert(pause_reason(f) == "animations are turned off");
}

void test_power_saver_ignores_the_switch() {
    var f = facts(true, false, true, true, false);
    assert(pause_reason(f) == "power saver is on");
    f = facts(true, false, true, false, true);
    assert(pause_reason(f) == "power saver is on");
}

void test_precedence() {
    // everything at once: the reason shown is the one the user can least override
    assert(pause_reason(facts(false, true, true, true, true)) == "animations are turned off");
    assert(pause_reason(facts(true, true, true, true, true)) == "Reduce motion is on");
    assert(pause_reason(facts(true, false, true, true, true)) == "power saver is on");
    assert(pause_reason(facts(true, false, false, true, true)) == "running on battery");
}

void test_every_combination() {
    for (int bits = 0; bits < 32; bits++) {
        bool animations = (bits & 1) != 0, reduce = (bits & 2) != 0, saver = (bits & 4) != 0;
        bool battery = (bits & 8) != 0, pause_on_battery = (bits & 16) != 0;
        bool paused = pause_reason(facts(animations, reduce, saver, battery, pause_on_battery)) != "";

        // stated independently of the implementation's if-chain
        bool expected = !animations || reduce || saver || (battery && pause_on_battery);
        if (paused != expected)
            error("animations=%s reduce=%s saver=%s battery=%s switch=%s: paused=%s",
                  animations.to_string(), reduce.to_string(), saver.to_string(),
                  battery.to_string(), pause_on_battery.to_string(), paused.to_string());

        // the two rules that must never be broken
        if (reduce || !animations) assert(paused);
        if (animations && !reduce && !saver && !battery) assert(!paused);
    }
}

int main(string[] args) {
    Test.init(ref args);
    Test.add_func("/pause/animates-by-default", test_animates_by_default);
    Test.add_func("/pause/battery-follows-the-switch", test_battery_follows_the_switch);
    Test.add_func("/pause/reduced-motion-always-wins", test_reduced_motion_always_wins);
    Test.add_func("/pause/power-saver-ignores-the-switch", test_power_saver_ignores_the_switch);
    Test.add_func("/pause/precedence", test_precedence);
    Test.add_func("/pause/every-combination", test_every_combination);
    return Test.run();
}
