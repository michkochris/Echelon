/******************************************************************************
- Filename:    include/archutils/fs.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Public libarchutils C89 API header for jail-safe filesystem, link, metadata, and rootfs primitives
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef OMNI_STRATA_H
#define OMNI_STRATA_H

#include "utility_mirrormatter.h"
#include "utility_neomatter.h"
#include "utility_protomatter.h"
#include "utility_redmatter.h"
#include "utility_spinmatter.h"
#include "utility_truematter.h"
#include "utility_voidmatter.h"

#ifdef __cplusplus
extern "C" {
#endif

#define omni_api_mkdir            omni_neomatter_mkdir
#define omni_api_copy_tree        omni_neomatter_copy_tree
#define omni_api_remove           omni_voidmatter_remove
#define omni_api_link             omni_mirrormatter_link
#define omni_api_chmod            omni_spinmatter_chmod
#define omni_api_chown            omni_spinmatter_chown
#define omni_api_touch            omni_spinmatter_touch
#define omni_api_readlink_f       omni_truematter_readlink_f
#define omni_api_bootstrap_rootfs omni_protomatter_bootstrap_rootfs

#ifdef __cplusplus
}
#endif

#endif /* OMNI_STRATA_H */
