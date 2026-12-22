#include <CHGame.h>
#include <AtmFx.h>

// Place the compact stream in /ATMFX/CHORD.BIN on the card.
void setup() {
    chgame.boot();
    gfx_begin(GFX_DIV2, GFX_12BPP);
    atmfx::begin();
    if (atmfx::sdInit())
        atmfx::playFile("CHORD.BIN");
}

void loop() {
    gfx_wait();
    atmfx::service();
}
