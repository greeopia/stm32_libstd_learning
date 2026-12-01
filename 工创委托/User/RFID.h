#pragma once

#include <stdint.h>

#define RFID_MAX_PAYLOAD_SIZE 64u
#define RFID_MAX_FRAME_SIZE   (RFID_MAX_PAYLOAD_SIZE + 3u)
#define RFID_BLOCK_SIZE       16u

typedef struct {
    uint8_t raw_length;
    uint8_t raw[RFID_MAX_FRAME_SIZE]; /* 包含 7F、LEN、数据和 XOR。 */
    uint8_t address;
    uint8_t type;
    uint8_t status;
    /* 卡片信息的长度字段；信息从 raw[7] 开始，不猜测 0x56 的含义。 */
    uint16_t card_info_length;
    uint8_t has_block;
    uint8_t block[RFID_BLOCK_SIZE]; /* 二进制数据，不保证有字符串结束符。 */
} RFID_Frame;

typedef struct {
    uint32_t valid_frames;
    uint32_t checksum_errors;
    uint32_t length_errors;
    uint32_t format_errors;
    uint32_t timeouts;
    uint32_t stream_resets;
    uint32_t rx_overflows;
    uint32_t uart_errors;
} RFID_Stats;

/* USART1: PA9 TX / PA10 RX, 9600 上电配置后切到 115200，RXNE 接收。 */
void ReadCardInit(void);

/* 仅在主循环调用：1=取到一帧；0=暂无完整有效帧，不改写 frame。
   now_ms 使用 get_tick_ms()；可连续调用取出粘在一起的多帧。 */
uint8_t RFID_TryReadFrame(RFID_Frame *frame, uint32_t now_ms);
void RFID_GetStats(RFID_Stats *stats);

/* 应用层：新卡立即读第 4 块，空块改读第 1 块，成功后提交 GB2312 文本。
   两个函数都只在主循环调用；RFID_Task 独占接收帧，不再另外取帧。 */
#define RFID_REPLY_TIMEOUT_MS    100u
#define RFID_READ_MAX_ATTEMPTS   3u
/* 每次点位读块完成后 PA8 低电平亮灯的时长；同卡重复上报不刷新。 */
#define RFID_POINT_LED_ON_MS     800u

typedef struct {
    uint32_t received_frames;
    uint32_t read_requests;
    uint32_t read_timeouts;
    uint32_t read_errors;
    uint32_t completed_cards;
    uint32_t ignored_responses;
    uint32_t speech_queue_full;
    uint8_t last_status;
    uint8_t last_text_length;
    uint8_t last_text[RFID_BLOCK_SIZE];
    uint8_t led_on;
} RFID_AppStats;

void RFID_AppInit(uint32_t now_ms);
void RFID_Task(uint32_t now_ms);
void RFID_GetAppStats(RFID_AppStats *stats);

/* USART2: PA2 TX / PA3 RX, 9600 8N1；查询 TXE 非阻塞发送，RXNE 缓存回复。 */
void Beer_init(void);

/* 主循环调用：1=已写入 DR；0=硬件暂忙。不等待 TXE/TC。 */
uint8_t Beer_TryWriteByte(uint8_t data);
uint8_t Beer_TxComplete(void);

/* 主循环每次取一个原始字节；1=取到，0=队列空或指针无效，支持 0x00。 */
uint8_t Beer_TryReadByte(uint8_t *data);
