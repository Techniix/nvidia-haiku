project('GraphicsPrefs', 'cpp', 'c',
	default_options: ['cpp_std=c++20']
)

# Quasar's Graphics preferences (docs/graphics-prefs.md).

cpp = meson.get_compiler('cpp')

dep_nvrm_client_cpp = dependency('nvrm-client-cpp')
dep_nvkms_client_cpp = dependency('nvkms-client-cpp')
dep_be = cpp.find_library('be')
# B_TRANSLATE() finds the application's catalog through it.
dep_localestub = cpp.find_library('localestub')
# BFilePanel, to pick a program for its own hang timeout.
dep_tracker = cpp.find_library('tracker')

graphics = executable('Graphics',
	'GraphicsPrefs.cpp',
	'PageScroller.cpp',
	'GpuInfo.cpp',
	'DisplayInfo.cpp',
	'SettingsFile.cpp',
	dependencies: [
		dep_nvrm_client_cpp,
		dep_nvkms_client_cpp,
		dep_be,
		dep_localestub,
		dep_tracker,
	],
	install: true,
	install_dir: 'preferences',
)

# The application resources (signature, version) go into the executable
# after linking, as Haiku's own build does: rc compiles the .rdef, xres adds
# it, mimeset turns it into the file's attributes.
rc = find_program('rc')
xres = find_program('xres')
mimeset = find_program('mimeset')
graphics_rsrc = custom_target('GraphicsPrefs.rsrc',
	input: 'GraphicsPrefs.rdef',
	output: 'GraphicsPrefs.rsrc',
	command: [rc, '-o', '@OUTPUT@', '@INPUT@'],
)
custom_target('Graphics-resources',
	input: [graphics, graphics_rsrc],
	output: 'Graphics.resources-added',
	command: ['sh', '-c', '"$1" -o "$2" "$3" && "$4" -f "$2" && touch "$5"', 'sh',
		xres, '@INPUT0@', '@INPUT1@', mimeset, '@OUTPUT@'],
	build_by_default: true,
)
# Installing copies the file without its attributes, and Tracker shows an
# application's icon from them: make them again from the resources.
meson.add_install_script('sh', '-c',
	'"$1" -f "$MESON_INSTALL_DESTDIR_PREFIX/preferences/Graphics"', 'sh',
	mimeset)

# Translations: GraphicsPrefs/locales/<language>.catkeys, made from
# en.catkeys (tools/update-catkeys.sh), compiled into catalogs where Haiku
# looks for the application's (data/locale/catalogs/<signature>). List a
# language here when its file is added.
catalog_signature = 'x-vnd.Quasar-GraphicsPrefs'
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
