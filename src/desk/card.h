/* Always-on todo card (read-only). Drag it with the mouse to move it.
 *
 * Shows ~/notes/todo.md and redraws when it changes. Edit with
 * ~/.config/rofi/scripts/todo.sh. It shows on the focused monitor; toggling
 * while it's on another monitor brings it over instead of hiding it. */
#ifndef DESK_CARD_H
#define DESK_CARD_H

void card_start(void);
void card_toggle(void);    /* show or hide, on the focused monitor */
void card_come_here(void); /* move to the focused monitor, shown or not */

#endif
