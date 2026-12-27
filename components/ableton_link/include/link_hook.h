// link_hook.h: lwIP includes this (ESP_IDF_LWIP_HOOK_FILENAME, CMakeLists.txt): each IPv4 packet is shown to
// link_packet_in (link_sync.cpp) first, which takes Link Audio's sound. By its socket, 32 packets could wait, 90 ms:
// WiFi pauses for longer now and then, and then they come all at once
#pragma once
struct pbuf;
#ifdef __cplusplus
extern "C"
#endif
int link_packet_in(struct pbuf *p);         // 1: taken, and freed
#define LWIP_HOOK_IP4_INPUT(p, netif) link_packet_in(p)
