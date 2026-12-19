project('QuasarSetup', 'cpp',
	default_options: ['cpp_std=c++17']
)

# Quasar Setup (docs/QUASAR-SETUP.md, M-36): for now the command line
# quasar-setup (detect, scan, install, verify). The window follows.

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
