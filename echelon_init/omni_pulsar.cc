/*******************************************************************************
 * Omnivault / Upper Echelon (/INIT)
 * Tier 2: Archive & Compression Engine / High-Energy Streamer (Pure C++20)
 *
 * - Filename:    omni_pulsar.cc
 * - Layer Tier:  Tier 2 (High-Level Heavy Lifters)
 * - Language:    C++20 (-fno-exceptions -fno-rtti)
 * - Description: Implements multi-threaded archive streaming and extraction
 *                ('tar', 'ar', gzip, xz, zstd) wrapping Layer-1 C89 contracts.
 *
 * Author / Maintainer: Christopher Michael Michko <michkochris@gmail.com> & Gemini AI Architect
 * License: GNU General Public License v3.0 (GPLv3)
 * 🛡️ GPLv3 is the platinum shield of open source software and freedom—turning code
 * into a permanent public asset that protects builders and users from patent warfare
 * and locked-down hardware.
 ******************************************************************************/

#include <iostream>
#include <string_view>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "omni_bridge.h"

extern "C" {
#include "utility_archive_contracts.h"
#include "utility_submatter.h"
#include "utility_matter.h"
#include "utility_rawmatter.h"
}

extern "C" int omni_pulsar_main(int argc, char **argv) {
    if (argc < 3) {
        std::cout << "Omnivault Pulsar Archive Streamer (tar/ar orchestration)\n";
        std::cout << "Usage: tar {{-xf|-cf}} <archive_file> [target_dir_or_files...]\n";
        return 1;
    }

    std::string_view mode(argv[1]);
    const char *archive_path = argv[2];

    if (mode == "-xf" || mode == "--extract") {
        const char *target_dir = (argc >= 4) ? argv[3] : ".";
        std::cout << "[Pulsar] Extracting archive '" << archive_path << "' -> '" << target_dir << "'...\n";

        int fd = open(archive_path, O_RDONLY);
        if (fd < 0) {
            std::cerr << "[Pulsar] error: failed to open archive file: " << archive_path << "\n";
            return 1;
        }

        utility_raw_fd_ctx_t fd_ctx;
        utility_stream_t file_stream;
        utility_rawmatter_init_fd_stream(&file_stream, &fd_ctx, fd, 1, 0);

        utility_tar_opts_t opts;
        std::memset(&opts, 0, sizeof(opts));
        opts.max_entry_bytes = 1024ULL * 1024ULL * 512ULL; /* 512MB cap per entry */
        opts.max_total_bytes = 1024ULL * 1024ULL * 2048ULL; /* 2GB cumulative cap */
        opts.strip_leading_dot = 1;

        utility_matter_status_t st = utility_submatter_extract_to_dir(&file_stream, target_dir, &opts, 0);
        utility_rawmatter_close(&file_stream);

        if (st != UTILITY_MATTER_OK) {
            std::cerr << "[Pulsar] error: archive extraction failed with status code " << static_cast<int>(st) << "\n";
            return 1;
        }

        std::cout << "[Pulsar] Archive extraction completed successfully.\n";
        return 0;
    }
    else if (mode == "-cf" || mode == "--create") {
        if (argc < 4) {
            std::cerr << "[Pulsar] error: creation requires source directory or files.\n";
            return 1;
        }
        const char *src_dir = argv[3];
        std::cout << "[Pulsar] Creating archive '" << archive_path << "' from '" << src_dir << "'...\n";

        int fd = open(archive_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) {
            std::cerr << "[Pulsar] error: failed to create archive output file: " << archive_path << "\n";
            return 1;
        }

        utility_raw_fd_ctx_t fd_ctx;
        utility_stream_t file_stream;
        utility_rawmatter_init_fd_stream(&file_stream, &fd_ctx, fd, 1, 0);

        utility_tar_opts_t opts;
        std::memset(&opts, 0, sizeof(opts));

        utility_matter_status_t st = utility_submatter_create_tar(src_dir, &file_stream, &opts);
        utility_rawmatter_close(&file_stream);

        if (st != UTILITY_MATTER_OK) {
            std::cerr << "[Pulsar] error: archive creation failed with status code " << static_cast<int>(st) << "\n";
            return 1;
        }

        std::cout << "[Pulsar] Archive creation completed successfully.\n";
        return 0;
    }

    std::cerr << "[Pulsar] error: unknown archive mode '" << mode << "' (use -xf or -cf)\n";
    return 1;
}
