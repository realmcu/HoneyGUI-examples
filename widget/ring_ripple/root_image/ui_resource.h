#if defined _HONEYGUI_SIMULATOR_
extern unsigned char *resource_root;

#define   RING_RIPPLE_A4_BIN                       (void *)(resource_root + 0x00000038)

#else
#define   RING_RIPPLE_A4_BIN                       (void *)(0x704d1438)

#endif
