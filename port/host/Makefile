# Host tests and the preview renderer for the port (no SDL, no ESP-IDF).
#   make test        the port's pure geometry (pt_screen)
#   make preview     renders the real tank -> world.ppm + panel.ppm
CC      ?= cc
CFLAGS  := -O2 -std=c11 -Wall -Wextra -I../../firmware/main -I../../common -I../../sim
COMMON  := $(addprefix ../../common/, tank.c advisor.c render.c backgrounds.c icons.c \
             vicons.c icons4.c progression.c setup.c audio.c notice.c sounds.c battery.c \
             update.c wifi_nets.c advanced.c shelf.c boot_show.c passport.c link.c \
             tank_link.c collection.c gift.c sdgift.c swap.c jelly.c octo.c octopus.c \
             school.c piranha_spike.c lib_thumbs.c lib_pics.c xt_notice.c)
# the sim's file-backed persistence and no-network port stand in for the board's
SIMPORT := ../../sim/persist_port_sim.c ../../sim/net_port_sim.c

test: test_pt_screen test_pt_screen_sq
	./test_pt_screen
	./test_pt_screen_sq

test_pt_screen: test_pt_screen.c ../../firmware/main/pt_screen.c ../../firmware/main/pt_screen.h
	$(CC) $(CFLAGS) -o $@ test_pt_screen.c ../../firmware/main/pt_screen.c -lm

# the companion square world (TANK_240SQ): 448x448, fills the panel, no bars
test_pt_screen_sq: test_pt_screen.c ../../firmware/main/pt_screen.c ../../firmware/main/pt_screen.h
	$(CC) $(CFLAGS) -DTANK_240SQ=1 -o $@ test_pt_screen.c ../../firmware/main/pt_screen.c -lm

preview: preview.c ../../firmware/main/pt_screen.c $(COMMON) $(SIMPORT)
	$(CC) $(CFLAGS) -o $@ preview.c ../../firmware/main/pt_screen.c $(COMMON) $(SIMPORT) -lm

clean:
	rm -f test_pt_screen test_pt_screen_sq preview

.PHONY: test preview clean
