# components/host_tests.mk -- EVERY HOST TEST RUNS UNDER THE ADDRESS AND UNDEFINED-BEHAVIOUR SANITIZERS (2026-12-10).
# The host tests are where tellyboy's portable code and its hand-over points are checked; the sanitizers make an
# out-of-bounds access, a use after free, a signed overflow, a misaligned load or a shift past a type's width a test
# failure there, where on a board it is silence or a wrong picture. They cost the test a few times its run time and
# nothing in any image: no board build reads this file. A finding stops the test (-fno-sanitize-recover=all).
#
#   include <path>/components/host_tests.mk
#   CFLAGS += $(TB_HOST_SANITIZE)          (straight after the test's own CFLAGS, so what is derived from it has them)
TB_HOST_SANITIZE := -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g

# A TEST IS REBUILT WHEN ANY HEADER CHANGES. Each test's rule lists the headers its author thought of, and a header left
# off kept a stale binary running: a fixed audio header went on failing its sanitizer test from the old build
# (2026-12-10). Make 3.81, the one this machine has, has no way to add a prerequisite to every target, so this does the
# same when the file is read: if any header of tellyboy's own code is newer than this directory's stamp, the compiled
# test binaries here (and their objects) are deleted, and make builds them again from the sources as they are now. The
# stamp then records the time. A header change costs one rebuild of the tests; an unchanged tree costs one search.
# ONLY IN A TESTS DIRECTORY: the CH559's board Makefile includes this file for its host tests' flags, and its own
# directory holds no test binaries (they are under build/host, built by rules that list their sources).
ifeq ($(notdir $(CURDIR)),tests)
TB_HOST_TREE  := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))..)
TB_HOST_STAMP := .tb_host_headers.stamp
TB_HOST_NEWER := $(shell find $(TB_HOST_TREE)/components $(TB_HOST_TREE)/mcu $(TB_HOST_TREE)/shared -name '*.h' \
                   $(if $(wildcard $(TB_HOST_STAMP)),-newer $(TB_HOST_STAMP)) -print 2>/dev/null | head -n 1)
ifneq ($(TB_HOST_NEWER),)
TB_HOST_STALE := $(shell for f in $$(find . -maxdepth 1 -type f \( -perm -u+x ! -name '*.*' -o -name '*.o' \)); do \
                   case "$$(file -b "$$f")" in (Mach-O*|ELF*) rm -f "$$f"; rm -rf "$$f.dSYM";; esac; done; \
                   touch $(TB_HOST_STAMP))
endif
endif
