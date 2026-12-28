#pragma once
extern int g_sleeps; // a test advances its fake clock here
void onSleep();
inline int usleep(unsigned) { ++g_sleeps; onSleep(); return 0; }
