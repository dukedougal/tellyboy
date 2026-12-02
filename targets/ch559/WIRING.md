# Connecting the CH559 board to a television

The web flasher's page shows this file's paragraphs and `wiring.svg` at the head of the board's
programs. One paragraph a blank-line-separated block; this heading and this paragraph are not shown.

Hold the board so the pin names printed on it read the right way up. It has two long pin headers, one along the top edge and one along the bottom, each two pins deep. Everything you need is on the upper row of the TOP header.

VIDEO is the pin labelled P32. Count along that row from the right-hand end: it is the 7th pin. Connect it to the centre of the TV's video plug (yellow).

AUDIO is the pin labelled P44. It is the 1st pin, at the right-hand end of the same row. Connect it to the centre of the TV's audio plug (white or red). Only the programs with sound use it.

GROUND is any pin labelled GND: the four at the left-hand end of the same row are the nearest. Connect it to the outer ring of both plugs.

Nothing else is needed: no resistors and no other parts. The board is powered by its USB cable, with its J1 jumper on 5V.
