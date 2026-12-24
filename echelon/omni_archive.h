/******************************************************************************
- Filename:    include/archutils/archive.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Public libarchutils C89 API header for archive (ar/tar/.deb) and decompression streams
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef OMNI_ARCHIVE_H
#define OMNI_ARCHIVE_H

#include "utility_darkmatter.h"
#include "utility_exomatter.h"
#include "utility_fluxmatter.h"
#include "utility_oddmatter.h"
#include "utility_submatter.h"

#ifdef __cplusplus
extern "C" {
#endif

/* High-level libarchutils aliases */
#define omni_api_ar_extract      omni_darkmatter_extract_file
#define omni_api_tar_extract_dir omni_submatter_extract_to_dir
#define omni_api_deb_extract     omni_exomatter_extract_deb

#ifdef __cplusplus
}
#endif

#endif /* OMNI_ARCHIVE_H */
