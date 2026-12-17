project('GraphicsPrefs', 'cpp', 'c',
	default_options: ['cpp_std=c++20']
)

# Quasar's Graphics preferences (docs/graphics-prefs.md).

cpp = meson.get_compiler('cpp')

dep_nvrm_client_cpp = dependency('nvrm-client-cpp')
dep_nvkms_client_cpp = dependency('nvkms-client-cpp')
dep_be = cpp.find_library('be')

executable('Graphics',
	'GraphicsPrefs.cpp',
	'GpuInfo.cpp',
	'DisplayInfo.cpp',
	'SettingsFile.cpp',
	dependencies: [
		dep_nvrm_client_cpp,
		dep_nvkms_client_cpp,
		dep_be,
	],
	install: true,
	install_dir: 'preferences',
)
