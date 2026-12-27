#pragma once
#import <Foundation/Foundation.h>
#include "winkeys.h"
static const int64_t WIN_MARK=0x444C4E4B; // same tag as MARK in main.mm
void winActionsStart();void winAct(WinKeys::Act);WinKeys::App winFront();bool winTyping();bool winCutPending();NSString*winNextLanguage();
