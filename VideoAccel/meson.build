project('VideoAccel', 'cpp',
	default_options: ['cpp_std=c++20']
)

# "nvk", the Media Kit video back end (Renga's <VideoAcceleration.h>) on
# NVK's Vulkan Video through FFmpeg (docs/VIDEO.md). Built only where
# Renga's FFmpeg development files (ffmpeg6_devel) and the interface header
# are installed; otherwise skipped with a message.

cpp = meson.get_compiler('cpp')

dep_avcodec = dependency('libavcodec', version: '>= 60', required: false)
dep_avutil = dependency('libavutil', version: '>= 58', required: false)
# Only the Vulkan headers (FFmpeg's hwcontext_vulkan.h includes them); the
# loader comes through libavutil.
has_vulkan = cpp.has_header('vulkan/vulkan.h')
has_header = cpp.has_header('media/VideoAcceleration.h',
	args: ['-I/boot/system/develop/headers/private'])

if dep_avcodec.found() and dep_avutil.found() and has_header and has_vulkan
	shared_module('nvk',
		'NvkVideoAccelerator.cpp',
		cpp_args: ['-I/boot/system/develop/headers/private'],
		dependencies: [dep_avcodec, dep_avutil],
		name_prefix: '',
		link_args: ['-Wl,--no-undefined', '-lbe'],
		gnu_symbol_visibility: 'hidden',
		install: true,
		install_dir: 'add-ons/media/video_accelerators',
	)
else
	message('Skipping the nvk video back end: needs ffmpeg6_devel '
		+ '(libavcodec, libavutil), the Vulkan headers and '
		+ 'media/VideoAcceleration.h')
endif
