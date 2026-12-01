project('event-horizon-plugin', ['c', 'vala'], version: '0.1.0', license: 'GPL-3.0-only')

cc = meson.get_compiler('c')

# The shell plugin needs Singularity's development files. Without them the
# standalone program and the tests still build, which is what CI does.
singularity = dependency('singularity-1.0', required: get_option('plugin'))

# pack_host.vapi lives next to the sources; libsingularity's sits under its prefix.
vala_args = ['--vapidir', meson.current_source_dir(), '--pkg', 'pack_host']
if singularity.found()
  vala_args += ['--vapidir', singularity.get_variable('prefix') / 'share/vala/vapi']
endif
add_project_arguments(vala_args, language: 'vala')

epoxy = cc.find_library('epoxy')    # C only: there is no Vala binding for it
libm = cc.find_library('m', required: false)

common_deps = [
  dependency('gtk4'),
  dependency('gtk4-layer-shell-0'),
  dependency('json-glib-1.0'),
  epoxy,
  libm,
]
common_sources = files(
  'pack_host.c',
  'wallpaper_window.vala',
  'pause_monitor.vala',
  'pause_policy.vala',
  'settings.vala',
)

if singularity.found()
  plugin_dir = get_option('datadir') / 'singularity/plugins/event-horizon'
  shared_module('event-horizon',
    common_sources, 'plugin.vala',
    dependencies: common_deps + [singularity, dependency('libpeas-2')],
    install: true,
    install_dir: plugin_dir,
  )
  install_data('event-horizon.plugin', install_dir: plugin_dir)
  install_subdir('../pack', install_dir: plugin_dir)
endif

executable('event-horizon-wallpaper',
  common_sources, 'standalone.vala',
  dependencies: common_deps,
  install: false,
)

# ---- tests: no GPU, no display ----

# The manifest parser, against broken packs. A GLib critical fails it.
test_pack_host = executable('test-pack-host',
  'tests/test_pack_host.c', 'pack_host.c',
  dependencies: [dependency('glib-2.0'), dependency('json-glib-1.0'), epoxy, libm],
  install: false,
)
test('pack-host', test_pack_host,
  env: ['G_DEBUG=fatal-criticals', 'EH_PACK_DIR=' + meson.current_source_dir() / '../pack'],
)

# The pause decision, over every combination of its inputs.
test_pause_policy = executable('test-pause-policy',
  'tests/test_pause_policy.vala', 'pause_policy.vala',
  dependencies: [dependency('glib-2.0'), dependency('gobject-2.0')],
  install: false,
)
test('pause-policy', test_pause_policy)
