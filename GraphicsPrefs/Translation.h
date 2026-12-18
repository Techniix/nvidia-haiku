#pragma once

/*
 * The Graphics preferences' strings are translated through Haiku's catalogs
 * under one context. The query code (GpuInfo, DisplayInfo) is also built
 * into host tests and into display-report, which print English, so it only
 * marks its fixed strings with GP_MARK() for collection; the window looks
 * them up with B_TRANSLATE_NOCOLLECT() when it shows them.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#ifdef __HAIKU__
#	include <Catalog.h>
#	define GP_MARK(string) B_TRANSLATE_MARK(string)
#else
#	define GP_MARK(string) (string)
#endif

// After Catalog.h, which undefines it.
#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Graphics"
