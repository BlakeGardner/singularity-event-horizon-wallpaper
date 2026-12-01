project('event-horizon-plugin', ['c', 'vala'], version: '0.1.0', license: 'GPL-3.0-only')

cc = meson.get_compiler('c')
singularity = dependency('singularity-1.0')

# pack_host.vapi lives next to the sources; libsingularity's sits under its prefix.
add_project_arguments(
  '--vapidir', meson.current_source_dir(),
  '--vapidir', singularity.get_variable('prefix') / 'share/vala/vapi',
  '--pkg', 'pack_host',
  language: 'vala',
)

common_deps = [
  dependency('gtk4'),
  dependency('gtk4-layer-shell-0'),
  dependency('json-glib-1.0'),
  cc.find_library('epoxy'),   # C only: there is no Vala binding for it
  cc.find_library('m', required: false),
]
common_sources = files('pack_host.c', 'wallpaper_window.vala', 'pause_monitor.vala', 'settings.vala')

plugin_dir = get_option('datadir') / 'singularity/plugins/event-horizon'

shared_module('event-horizon',
  common_sources, 'plugin.vala',
  dependencies: common_deps + [singularity, dependency('libpeas-2')],
  install: true,
  install_dir: plugin_dir,
)
install_data('event-horizon.plugin', install_dir: plugin_dir)
install_subdir('../pack', install_dir: plugin_dir)

executable('event-horizon-wallpaper',
  common_sources, 'standalone.vala',
  dependencies: common_deps,
  install: false,
)
