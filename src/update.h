// Keeps the game the same as the published one of the Exvius Offline project.
#pragma once

// At each start, before anything of the game is open. It costs no time: a thread asks for the newest version. When
// there is one, the program starts again with --update, before the player can do anything.
void look_for_update(bool allowed);
bool update_open();   // it may still find one, or has
bool update_found();
void update_game();  // with --update: loads and installs it, with a window that shows how far it is
