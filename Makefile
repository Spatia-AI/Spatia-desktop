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

SOURCES = $(wildcard $(SRC_DIR)/*.c $(SRC_DIR)/$(WB)/*.c)

OBJECTS = $(addprefix $(OBJ_DIR)/,$(notdir $(SOURCES:.c=.o)))
vpath %.c $(SRC_DIR) $(SRC_DIR)/$(WB)

all: directories $(DESTDIR)/$(LIBNAME)

directories:
	@mkdir -p $(OBJ_DIR)
	@mkdir -p $(DESTDIR)

$(OBJ_DIR)/%.o: %.c | directories
	$(CC) $(CFLAGS) -I$(INCLUDE_DIR) -I$(SRC_DIR) -c $< -o $@

$(OBJ_DIR)/spatia-desktop.o: web/spatia-desktop.js web/spatia-desktop.css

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
