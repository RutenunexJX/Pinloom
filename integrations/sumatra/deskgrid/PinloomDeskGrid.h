/* Pinloom paired reader integration. License: GPLv3 (see COPYING). */
#pragma once

#include <string>
struct MainWindow;

struct DeskGridPdfPosition {
    int page = 0;
    float zoom = 0;
};

enum class DeskGridStartup { Ordinary, Prepared, Failed };
DeskGridStartup ConfigurePinloomDeskGrid();
bool OpenPinloomDeskGridDocument();
bool PinloomDeskGridOpening();
const std::string& PinloomDeskGridLibrary();
void FinishPinloomDeskGrid();

bool ResolvePinloomDeskGridPdf(const std::string& target, const std::string& locator,
                             std::string& position, std::string& library, std::string& profile, std::string& error);
bool PreparePinloomDeskGridPosition(MainWindow* win, const std::string& payload, DeskGridPdfPosition& initial);
std::string QuotePinloomJson(const std::string& text);
