/******************************************************************************
- Filename:    include/archutils/digest.h
- Author:      <michkochris@gmail.com>
- Date:        2026-11-28
- Description: Public libarchutils C89 API header for clean-room MD5 and SHA-256 digests
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef OMNI_SIGIL_H
#define OMNI_SIGIL_H

#include "utility_digestion.h"

#ifdef __cplusplus
extern "C" {
#endif

#define omni_api_md5_file        omni_digest_file_md5
#define omni_api_sha256_file     omni_digest_file_sha256
#define omni_api_verify_manifest omni_digest_verify_manifest

#ifdef __cplusplus
}
#endif

#endif /* OMNI_SIGIL_H */
