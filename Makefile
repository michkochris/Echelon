# ******************************************************************************
# * Filename:    Makefile
# * Author:      <michkochris@gmail.com>
# * Date:        2026-03-04
# * Description: 🪐 Echelon Init System — Solarus (ANSI C89 PID 1) & Titan (C++20 Supervisor)
# *              Master Makefile delegating to echelon_init/
# * LICENSE:     GPLv3
# ******************************************************************************/

.DEFAULT_GOAL := all
.PHONY: all echelon_init clean clean-all install uninstall FORCE

all:
	@$(MAKE) -C echelon_init all

echelon_init:
	@$(MAKE) -C echelon_init echelon_init

clean:
	@$(MAKE) -C echelon_init clean

clean-all:
	@$(MAKE) -C echelon_init clean-all

install:
	@$(MAKE) -C echelon_init install

uninstall:
	@$(MAKE) -C echelon_init uninstall
