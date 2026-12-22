#include <CHGame.h>
#include <CHAtm.h>

// Place the compact stream in /CHATM/CHORD.BIN on the card.
void setup() {
    chgame.boot();
    gfx_begin(GFX_DIV2, GFX_12BPP);
    chatm::begin();
    if (chatm::sdInit())
        chatm::playFile("CHORD.BIN");
}

void loop() {
    gfx_wait();
    chatm::service();
}
