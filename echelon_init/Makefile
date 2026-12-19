# ******************************************************************************
# * Filename:    Makefile
# * Author:      <michkochris@gmail.com>
# * Date:        2026-03-04
# * Description: 🪐 Echelon Init System — Solarus (ANSI C89 PID 1) & Titan (C++20 Supervisor)
# *              Staged in _install/ (_install/sbin/init, _install/bin/echelon_init)
# * LICENSE:     GPLv3
# ******************************************************************************/

# --- ECHELON COLOR DEFINITIONS ---
C_RESET   = \033[0m
C_BOLD    = \033[1m
C_CYAN    = \033[1;36m
C_GREEN   = \033[1;32m
C_YELLOW  = \033[1;33m
C_BLUE    = \033[1;34m
C_PURPLE  = \033[1;35m
C_RED     = \033[1;31m

# --- COMPILER CONFIGURATION ---
CC       ?= clang
CXX      ?= clang++
PREFIX   ?= /usr/local
DESTDIR  ?=

CFLAGS   = -std=c89 -Wall -Wextra -O3 -ffunction-sections -fdata-sections -DNDEBUG -D_GNU_SOURCE -D_XOPEN_SOURCE=700 -DECHELON_STANDALONE_INIT -I.
CXXFLAGS = -std=c++20 -Wall -Wextra -O3 -ffunction-sections -fdata-sections -DNDEBUG -fno-exceptions -fno-rtti -DECHELON_STANDALONE_INIT -I.
LDFLAGS  = -Wl,--gc-sections
LIBS     = -lz -llzma -lzstd -pthread

# --- STAGING DIRECTORY (_install/) ---
INSTALL_DIR = _install
SBIN_DIR    = $(INSTALL_DIR)/sbin
BIN_DIR     = $(INSTALL_DIR)/bin
LIB_DIR     = $(INSTALL_DIR)/lib
INC_DIR     = $(INSTALL_DIR)/include

# --- PURE INIT SOURCE INVENTORY (STRICTLY NO PACKAGE MANAGER INSTALL/HANDLE/CRYPTO) ---
C_SOURCES   = omni_core.c omni_cli.c omni_solaris.c omni_orbit.c omni_vanguard.c omni_vector.c omni_matrix.c \
              utility_truematter.c utility_rawmatter.c utility_neomatter.c utility_voidmatter.c \
              utility_mirrormatter.c utility_spinmatter.c utility_darkmatter.c utility_fluxmatter.c \
              utility_oddmatter.c utility_submatter.c utility_exomatter.c utility_digestion.c \
              utility_redmatter.c utility_protomatter.c utility_graymatter.c utility_nullmatter.c \
              utility_psychic.c utility_antimatter.c utility_defensive.c utility_utilities.c utility_host.c \
              omni_ipc.c omni_broker.c omni_spawn.c omni_event_loop.c

CXX_SOURCES = omni_nebula.cc omni_pulsar.cc omni_quasar.cc omni_horizon.cc \
              omni_ion.cc omni_titan.cc omni_index.cc omni_tui.cc

C_OBJS      = $(C_SOURCES:.c=.o)
CXX_OBJS    = $(CXX_SOURCES:.cc=.o)

TARGET_BIN  = init

# --- MASTER TARGETS ---
.DEFAULT_GOAL := all
.PHONY: all compile binary echelon_init clean clean-all install uninstall FORCE

all: echelon_init
	@printf "$(C_CYAN)$(C_BOLD)🪐 _install/sbin/init$(C_RESET)\n"

%.o: %.c
	@printf "$(C_BLUE)  CC  $<$(C_RESET)\n"
	@$(CC) $(CFLAGS) -c $< -o $@

%.o: %.cc
	@printf "$(C_PURPLE)  CXX $<$(C_RESET)\n"
	@$(CXX) $(CXXFLAGS) -c $< -o $@

$(SBIN_DIR)/$(TARGET_BIN): $(C_OBJS) $(CXX_OBJS)
	@mkdir -p $(SBIN_DIR) $(BIN_DIR) $(INC_DIR)
	@printf "$(C_CYAN)$(C_BOLD)==> Linking Echelon PID 1 & Supervisor binary ($(SBIN_DIR)/$(TARGET_BIN))...$(C_RESET)\n"
	@$(CXX) $(CXXFLAGS) $(LDFLAGS) $(C_OBJS) $(CXX_OBJS) $(LIBS) -o $@
	@cd $(BIN_DIR) && ln -sf ../sbin/init echelon_init
	@cp -f *.h $(INC_DIR)/ 2>/dev/null || true

echelon_init: $(SBIN_DIR)/$(TARGET_BIN)

clean:
	@printf "$(C_YELLOW)==> Cleaning Echelon object files and staged binaries...$(C_RESET)\n"
	@rm -rf *.o *.d bin $(INSTALL_DIR)

clean-all: clean

install: all
	@mkdir -p $(DESTDIR)/sbin $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/include/echelon
	@cp -f $(SBIN_DIR)/init $(DESTDIR)/sbin/init
	@cp -f $(SBIN_DIR)/init $(DESTDIR)$(PREFIX)/bin/echelon_init
	@chmod 755 $(DESTDIR)/sbin/init $(DESTDIR)$(PREFIX)/bin/echelon_init
	@cp -f *.h $(DESTDIR)$(PREFIX)/include/echelon/ 2>/dev/null || true
	@printf "$(C_GREEN)==> Echelon PID 1 installation complete under /sbin/init and $(PREFIX).$(C_RESET)\n"

uninstall:
	@rm -f $(DESTDIR)/sbin/init $(DESTDIR)$(PREFIX)/bin/echelon_init
	@rm -rf $(DESTDIR)$(PREFIX)/include/echelon
	@printf "$(C_GREEN)==> Uninstallation complete.$(C_RESET)\n"
