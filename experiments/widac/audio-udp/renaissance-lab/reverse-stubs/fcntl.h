#pragma once
#define F_SETFL 4
#define O_NONBLOCK 2048
int fcntl(int,int,...);
