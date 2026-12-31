CC          := $(shell command -v gcc || command -v clang || command -v cc)
AR           = ar
ARFLAGS      = rcs
LIBNAME      = libspatia-desktop.a

DESTDIR     := lib
CFLAGS      := -O2 -std=c11 -Wall -Wextra -MMD -MP
PREFIX      ?= $(or $(MINGW_PREFIX),/usr/local)

INCLUDE_DIR  = include
SRC_DIR      = src
OBJ_DIR      = obj

ifneq ($(findstring _NT,$(shell uname -s)),)
   WB ?= wv2
else ifeq ($(shell uname -s),Darwin)
   WB ?= wkweb
else
   WB ?= wkgtk
endif

ifeq ($(WB),wkgtk)
   WB_CFLAGS := $(shell pkg-config --cflags gtk4 webkitgtk-6.0)
endif

SOURCES = $(wildcard $(SRC_DIR)/*.c $(SRC_DIR)/$(WB)/*.c $(SRC_DIR)/$(WB)/*.m)

OBJECTS = $(addprefix $(OBJ_DIR)/,$(addsuffix .o,$(basename $(notdir $(SOURCES)))))
vpath %.c $(SRC_DIR) $(SRC_DIR)/$(WB)
vpath %.m $(SRC_DIR)/$(WB)

all: directories $(DESTDIR)/$(LIBNAME)

directories:
	@mkdir -p $(OBJ_DIR)
	@mkdir -p $(DESTDIR)

$(OBJ_DIR)/%.o: %.c | directories
	$(CC) $(CFLAGS) $(WB_CFLAGS) -I$(INCLUDE_DIR) -I$(SRC_DIR) -I$(OBJ_DIR) -c $< -o $@

$(OBJ_DIR)/%.o: %.m | directories
	$(CC) $(CFLAGS) $(WB_CFLAGS) -I$(INCLUDE_DIR) -I$(SRC_DIR) -I$(OBJ_DIR) -c $< -o $@

$(OBJ_DIR)/spatia-desktop.o: web/spatia-desktop.js web/spatia-desktop.css
$(OBJ_DIR)/spatia-desktop.o: $(OBJ_DIR)/spatia-desktop.js.inc $(OBJ_DIR)/spatia-desktop.css.inc

# The bytes of a file as numbers separated by commas, for a compiler without #embed. od of macOS adds spaces at the end
# of a line and an empty line
$(OBJ_DIR)/%.inc: web/% | directories
	od -An -v -td1 $< | sed -e 's/^ *//' -e 's/ *$$//' -e '/^$$/d' -e 's/  */,/g' | sed -e '$$!s/$$/,/' > $@

$(OBJ_DIR)/wb: FORCE
	@mkdir -p $(OBJ_DIR)
	@if [ "$$(cat $@ 2>/dev/null)" != "$(WB)" ]; then echo $(WB) > $@; fi

$(DESTDIR)/$(LIBNAME): $(OBJECTS) $(OBJ_DIR)/wb | directories
	rm -f $@
	$(AR) $(ARFLAGS) $@ $(OBJECTS)

clean:
	@rm -rf $(OBJ_DIR) $(DESTDIR)

install: all
	install -d $(PREFIX)/lib $(PREFIX)/include
	install -m 644 $(DESTDIR)/$(LIBNAME) $(PREFIX)/lib
	install -m 644 $(INCLUDE_DIR)/*.h $(PREFIX)/include

-include $(OBJECTS:.o=.d)

.PHONY: all clean install directories FORCE
