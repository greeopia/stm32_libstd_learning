#pragma once

#include <stdint.h>

#define SOUND_STARTUP_MS       3000u
#define SOUND_QUEUE_CAPACITY   16u
#define SOUND_MAX_TEXT_SIZE    16u

typedef struct {
    uint32_t submitted_texts;
    uint32_t transmitted_texts; /* 只代表 UART TC，不能证明扬声器已读完。 */
    uint32_t received_bytes;
    uint8_t last_received_byte;
    uint8_t ready;
    uint8_t queued_texts;
} Sound_Stats;

/* Beer_init 后调用。启动等待期间仍可缓存卡块文字。 */
void Sound_Init(uint32_t now_ms);
void Sound_Task(uint32_t now_ms);
/* 复制 length 个原始 GB2312 字节；不发送 NUL，不转换为十六进制字符串。 */
uint8_t Sound_QueueText(const uint8_t *text, uint8_t length);
void Sound_GetStats(Sound_Stats *stats);
