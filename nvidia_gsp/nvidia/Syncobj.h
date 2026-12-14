#pragma once

/*
 * Renga's DRM sync object module (R-18, Renga 1424ffb4), as seen by the
 * kernel driver.
 *
 * <syncobj_module.h> is part of Renga's development headers on every image
 * from 2026.12.05-batch17 on, which tools/renga-setup.sh requires. The
 * module itself is optional at run time: when get_module() fails, the
 * driver leaves the syncobj ioctls unanswered.
 */

#include <syncobj_module.h>
