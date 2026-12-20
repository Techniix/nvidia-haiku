project('QuasarSetup', 'cpp',
	default_options: ['cpp_std=c++20']
)

# Quasar Setup (docs/QUASAR-SETUP.md, M-36): the command line
# quasar-setup (detect, scan, install, verify, repair, remove) and the
# window.

python = find_program('python3')

# The supported GPUs, from NVIDIA's README of the open kernel modules of
# the release Quasar is built from.
supported_gpus = custom_target('SupportedGpusData.h',
	input: ['../open-gpu-kernel-modules/README.md'],
	output: 'SupportedGpusData.h',
	command: [python, files('../tools/gen-supported-gpus.py'), '@INPUT@',
		'@OUTPUT@'],
)

executable('quasar-setup',
	'quasar-setup.cpp',
	'GpuDetect.cpp',
	'LeftoverScan.cpp',
	'Installer.cpp',
	'Verifier.cpp',
	supported_gpus,
	install: true,
	install_dir: 'bin',
)

# quasar-gl-check: GL through Zink on NVK and a render test, for verify.
# It goes in the quasar package, which brings Mesa (tools/make-package.sh);
# libEGL is loaded at run time, so it builds without EGL headers.
add_languages('c', native: false)
executable('quasar-gl-check',
	'quasar-gl-check.c',
	dependencies: meson.get_compiler('c').find_library('dl', required: false),
	install: true,
	install_dir: 'bin',
)

# quasar-vk-check: Vulkan finds NVK on the NVIDIA GPU, for verify, as Renga
# has no vulkaninfo (R-29). Also in the quasar package; libvulkan is loaded
# at run time, so only the Vulkan headers are needed to build it.
if meson.get_compiler('c').has_header('vulkan/vulkan.h')
	executable('quasar-vk-check',
		'quasar-vk-check.c',
		dependencies: meson.get_compiler('c').find_library('dl', required: false),
		install: true,
		install_dir: 'bin',
	)
endif

# The window, "Quasar Setup" (apps). It runs quasar-setup for anything that
# changes the system, and shares the core for what it shows.
cpp = meson.get_compiler('cpp')
setup_window = executable('Quasar Setup',
	'SetupWindow.cpp',
	'GpuDetect.cpp',
	'LeftoverScan.cpp',
	'Verifier.cpp',
	supported_gpus,
	dependencies: [
		cpp.find_library('be'),
		cpp.find_library('localestub'),
		# BFilePanel, to choose the package.
		cpp.find_library('tracker'),
	],
	install: true,
	install_dir: 'apps',
)

# Resources (signature, version, icon), as GraphicsPrefs/meson.build does.
rc = find_program('rc')
xres = find_program('xres')
mimeset = find_program('mimeset')
setup_rsrc = custom_target('QuasarSetup.rsrc',
	input: 'QuasarSetup.rdef',
	output: 'QuasarSetup.rsrc',
	command: [rc, '-o', '@OUTPUT@', '@INPUT@'],
)
custom_target('QuasarSetup-resources',
	input: [setup_window, setup_rsrc],
	output: 'QuasarSetup.resources-added',
	command: ['sh', '-c', '"$1" -o "$2" "$3" && "$4" -f "$2" && touch "$5"', 'sh',
		xres, '@INPUT0@', '@INPUT1@', mimeset, '@OUTPUT@'],
	build_by_default: true,
)
meson.add_install_script('sh', '-c',
	'"$1" -f "$MESON_INSTALL_DESTDIR_PREFIX/apps/Quasar Setup"', 'sh',
	mimeset)

# Translations: QuasarSetup/locales/<language>.catkeys, made from en.catkeys
# (tools/update-catkeys.sh QuasarSetup), compiled where Haiku looks for the
# application's catalogs. List a language here when its file is added.
catalog_signature = 'x-vnd.Quasar-Setup'
catalog_languages = get_option('catalog_languages')
linkcatkeys = find_program('linkcatkeys', required: catalog_languages.length() > 0)
foreach language : catalog_languages
	custom_target(language + '.catalog',
		input: 'locales' / language + '.catkeys',
		output: language + '.catalog',
		command: [linkcatkeys, '-o', '@OUTPUT@', '-s', catalog_signature,
			'-l', language, '@INPUT@'],
		install: true,
		install_dir: 'data/locale/catalogs' / catalog_signature,
	)
endforeach
