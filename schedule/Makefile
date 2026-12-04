# Schedule on Linux: `make` the calendar (schedule) and the garage host (schedule-host), `make check` their tests.
# The window code is the database viewer's (../viewer); the garage pages are ../web, linked from web/.
CTG ?= ../viewer
UI ?= ../viewer
PKGS := sdl3 freetype2 fontconfig
CPPFLAGS += -D_GNU_SOURCE -I. -I$(CTG) -I$(UI) $(shell pkg-config --cflags $(PKGS))
CFLAGS += -std=c23 -O2 -ffp-contract=off -Wall -Wextra
LDLIBS += $(shell pkg-config --libs $(PKGS)) -lm

.PHONY: all check install
all: schedule schedule-host

build/schema.inc: schema.sql embed.py | build
	python3 embed.py schema.sql $@ garage_schema

schedule: schedule.c garage_screen.c garage_screen.h store.c store.h build/schema.inc $(CTG)/view.c $(CTG)/view.h $(UI)/esc2.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -DSCHEDULE_GARAGE -Ibuild schedule.c garage_screen.c store.c $(CTG)/view.c $(LDLIBS) -lsqlite3 -o $@.new
	mv -f $@.new $@

schedule-host: server.c host_main.c store.c backup.c store.h build/schema.inc can/capture.c can/capture.h can/capture_os.h can/frame.c can/frame.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -Ibuild -I. host_main.c server.c store.c backup.c can/capture.c can/frame.c -lsqlite3 -pthread -o $@.new
	mv -f $@.new $@

build:
	mkdir -p $@

build/schedule_test: test/schedule_test.c schedule.c $(CTG)/view.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Werror test/schedule_test.c $(CTG)/view.c $(LDLIBS) -o $@.new
	mv -f $@.new $@

build/garage_screen_test: test/garage_screen_test.c schedule.c garage_screen.c garage_screen.h store.c build/schema.inc $(CTG)/view.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -DSCHEDULE_GARAGE -Ibuild test/garage_screen_test.c garage_screen.c store.c $(CTG)/view.c $(LDLIBS) -lsqlite3 -o $@.new
	mv -f $@.new $@

check: build/schedule_test build/garage_screen_test schedule-host
	SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software ./build/schedule_test
	CTG="$(CTG)" UI="$(UI)" sh test/mutants.sh
	SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software ./build/garage_screen_test
	python3 test/garage_test.py ./schedule-host web
	python3 test/https_test.py

install: all
	install -d $(HOME)/.local/bin $(HOME)/.local/share/applications
	install -d $(HOME)/.config/schedule
	test -e $(HOME)/.config/schedule/events.tsv || cp events.example $(HOME)/.config/schedule/events.tsv
	install -m755 schedule $(HOME)/.local/bin/schedule.new
	mv -f $(HOME)/.local/bin/schedule.new $(HOME)/.local/bin/schedule
	install -m755 schedule-host $(HOME)/.local/bin/schedule-host.new
	mv -f $(HOME)/.local/bin/schedule-host.new $(HOME)/.local/bin/schedule-host
	install -m755 lan_tls.py $(HOME)/.local/bin/schedule-https.new
	mv -f $(HOME)/.local/bin/schedule-https.new $(HOME)/.local/bin/schedule-https
	install -d $(HOME)/.local/share/schedule-app/web
	find -L web -maxdepth 1 -type f ! -name '*.c' ! -name '*.sh' -exec install -m644 -t $(HOME)/.local/share/schedule-app/web {} +
	sed 's|@BIN@|$(HOME)/.local/bin/schedule|g' schedule.desktop.in > $(HOME)/.local/share/applications/schedule.desktop.new
	mv -f $(HOME)/.local/share/applications/schedule.desktop.new $(HOME)/.local/share/applications/schedule.desktop
	update-desktop-database $(HOME)/.local/share/applications
