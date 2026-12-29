# rules.mk - librefaction build rules
#
# Copyright (C) 2026 Zach Podbielniak
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Included from Makefile after config.mk and the source lists.

$(GEN_VERSION_H): src/lfx-version.h.in config.mk
	@echo "  GEN     $@"
	@$(SED) -e 's/@VERSION_MAJOR@/$(VERSION_MAJOR)/g' \
		-e 's/@VERSION_MINOR@/$(VERSION_MINOR)/g' \
		-e 's/@VERSION_MICRO@/$(VERSION_MICRO)/g' \
		-e 's/@VERSION@/$(VERSION)/g' \
		$< > $@

$(PC_FILE): librefaction-$(API_VERSION).pc.in config.mk
	@echo "  GEN     $@"
	@$(SED) -e 's|@PREFIX@|$(PREFIX)|g' \
		-e 's|@LIBDIR@|$(LIBDIR)|g' \
		-e 's|@INCLUDEDIR@|$(INCLUDEDIR)|g' \
		-e 's|@VERSION@|$(VERSION)|g' \
		$< > $@

$(OUTDIR) $(OUTDIR)/tests $(GIROUTDIR):
	@$(MKDIR_P) $@

$(DEV_INCLUDE_DIR)/librefaction:
	@$(MKDIR_P) $(DEV_INCLUDE_DIR)
	@ln -sfn $(PROJECT_ROOT)/src $@

$(OBJDIR)/%.o: src/%.c $(GEN_VERSION_H) | $(DEV_INCLUDE_DIR)/librefaction
	@$(MKDIR_P) $(dir $@)
	@echo "  CC      $<"
	@$(CC) $(LIB_CFLAGS) -MMD -MP -c $< -o $@

$(LIB_STATIC): $(LIB_OBJS) | $(OUTDIR)
	@echo "  AR      $@"
	@$(AR) rcs $@ $(LIB_OBJS)

$(LIB_SHARED): $(LIB_OBJS) | $(OUTDIR)
	@echo "  LD      $@"
	@$(CC) $(LIB_LDFLAGS) -o $(LIB_SHARED_VERSION) $(LIB_OBJS) $(LIB_LIBS)
	@ln -sf $(notdir $(LIB_SHARED_VERSION)) $(LIB_SHARED_SONAME)
	@ln -sf $(notdir $(LIB_SHARED_SONAME)) $@

$(BIN): $(BIN_OBJS) $(LIB_SHARED)
	@echo "  LD      $@"
	@$(CC) -o $@ $(BIN_OBJS) $(EXE_LDFLAGS)

$(OUTDIR)/tests/%: tests/%.c $(LIB_SHARED) | $(OUTDIR)/tests
	@echo "  CC/LD   $@"
	@$(CC) $(BASE_CFLAGS) -MMD -MP -o $@ $< $(EXE_LDFLAGS)

$(GIROUTDIR)/$(GIR_FILE): $(LIB_SHARED) $(GIR_HDRS) $(LIB_SRCS) | $(GIROUTDIR)
	@echo "  GIR     $@"
	@LD_LIBRARY_PATH=$(PROJECT_ROOT)/$(OUTDIR):$(LRG_LIBDIR) \
	$(GIR_SCANNER) --quiet --warn-all --warn-error \
		--namespace=$(GIR_NAMESPACE) --nsversion=$(API_VERSION) \
		--identifier-prefix=Lfx --symbol-prefix=lfx \
		--c-include="librefaction.h" \
		--include=GObject-2.0 --include=Gio-2.0 --include=Graylib-1 \
		--add-include-path=$(GRAYLIB_DIR)/build/gir \
		--library=librefaction \
		--library-path=$(PROJECT_ROOT)/$(OUTDIR) \
		-DLIBREFACTION_COMPILATION $(CFLAGS_INC) $(subst -isystem ,-I,$(LRG_CFLAGS)) $(DEP_CFLAGS) \
		--cflags-begin $(CSTD) -D_GNU_SOURCE --cflags-end \
		--output=$@ $(GIR_HDRS) $(LIB_SRCS)

$(GIROUTDIR)/$(TYPELIB_FILE): $(GIROUTDIR)/$(GIR_FILE)
	@echo "  TYPELIB $@"
	@$(GIR_COMPILER) --includedir=$(GRAYLIB_DIR)/build/gir --output=$@ $<

.PHONY: install install-lib install-bin install-headers install-gir uninstall

install: install-lib install-bin install-headers
ifeq ($(BUILD_GIR),1)
install: install-gir
endif

install-lib: lib
	$(MKDIR_P) $(DESTDIR)$(LIBDIR) $(DESTDIR)$(PKGCONFIGDIR)
	$(INSTALL_DATA) $(LIB_STATIC) $(DESTDIR)$(LIBDIR)/
	$(INSTALL_PROGRAM) $(LIB_SHARED_VERSION) $(DESTDIR)$(LIBDIR)/
	ln -sf $(notdir $(LIB_SHARED_VERSION)) $(DESTDIR)$(LIBDIR)/$(notdir $(LIB_SHARED_SONAME))
	ln -sf $(notdir $(LIB_SHARED_SONAME)) $(DESTDIR)$(LIBDIR)/$(notdir $(LIB_SHARED))
	$(INSTALL_DATA) $(PC_FILE) $(DESTDIR)$(PKGCONFIGDIR)/

install-bin: bin
	$(MKDIR_P) $(DESTDIR)$(BINDIR)
	$(INSTALL_PROGRAM) $(BIN) $(DESTDIR)$(BINDIR)/

install-headers:
	@for h in $(PUBLIC_HDRS); do \
		d=$(DESTDIR)$(INCLUDEDIR)/librefaction/$$(dirname $${h#src/}); \
		$(MKDIR_P) $$d; $(INSTALL_DATA) $$h $$d/; \
	done

install-gir: gir
	$(MKDIR_P) $(DESTDIR)$(GIRDIR) $(DESTDIR)$(TYPELIBDIR)
	$(INSTALL_DATA) $(GIROUTDIR)/$(GIR_FILE) $(DESTDIR)$(GIRDIR)/
	$(INSTALL_DATA) $(GIROUTDIR)/$(TYPELIB_FILE) $(DESTDIR)$(TYPELIBDIR)/

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/librefaction
	rm -f $(DESTDIR)$(LIBDIR)/liblibrefaction.*
	rm -f $(DESTDIR)$(PKGCONFIGDIR)/$(PC_FILE)
	rm -rf $(DESTDIR)$(INCLUDEDIR)/librefaction
	rm -f $(DESTDIR)$(GIRDIR)/$(GIR_FILE) $(DESTDIR)$(TYPELIBDIR)/$(TYPELIB_FILE)

.PHONY: clean
clean:
	rm -rf $(BUILDDIR) $(PC_FILE) src/lfx-version.h

-include $(LIB_OBJS:.o=.d)
