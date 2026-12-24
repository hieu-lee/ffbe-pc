// The pages of the game (news, notices, rates), shown by Microsoft Edge WebView2 over the window,
// and the few ways out of the game: links and the bug report.
#pragma once
#include <string>
#include <vector>

#include "control.h"

void init_web();   // the Java classes
void web_frame();  // in every round of the main loop, also while the window is minimised
// The control command `page`:
//   page                    address, place and text of the open page
//   page shot FILE          saves a picture of it
//   page run SCRIPT         runs JavaScript in it and reports the value
//   page open URL [PARAMS]  shows a page on the whole screen, as the game would; PARAMS makes it a POST
//   page close
Result page_command(const std::vector<std::string>& words, bool begun, std::string& reply);
