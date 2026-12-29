// Save slots, export and import of the title screen (SaveSlots, SaveTransferActivity) and the
// safety of save files.
#pragma once
#include <string>

std::string slot_store(const std::string& name);  // name of a preferences store in the active slot
std::wstring active_campaign();
void open_saves();  // before the game starts: finishes a pending import or deletion, repairs a damaged save
void init_saves();
void saves_pick(const std::wstring& archive);  // tests: the file that the next import dialog "chooses"
