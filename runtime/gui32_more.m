/* The 64-bit layer's further Windows calls (w64/more.m: clipboard, BSTR, tokens, kernel32 pieces) built for 32-bit
   programs with a window. Their registrations are weak: a 32-bit runtime function of the same name still wins. */
#import <Cocoa/Cocoa.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#define DAISY_W32 1
#include "w32heap.h"
#include "../w64/more.m"
