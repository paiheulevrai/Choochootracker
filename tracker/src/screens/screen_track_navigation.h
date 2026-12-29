#pragma once

#include "screens.h"

void trackNavigationReset(void);
void trackNavigationFinishSetup(const AppScreen* screen);
bool trackNavigationOpenInstrument(int songRow, int chainRow, int phraseRow, int track);
bool trackNavigationReturnFromInsert(void);
