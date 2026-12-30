/* libogc 3.2.1: WPAD_Shutdown frees the Wii Remote structures (wiiuse_cleanup) after it has already freed their
   sockets, and before Bluetooth is shut down. A remote that is still connected can then use freed memory, which ends
   in an exception screen on the way out. The Makefile swaps that one call for this empty function. The memory goes
   away with the app anyway, and this is how libogc 3.1 behaved. */
struct wiimote_t;
void __wrap_wiiuse_cleanup(struct wiimote_t **wm, int count) { (void)wm; (void)count; }
