#include "RFID.h"
#include "sound.h"
#include "stm32f10x.h"                  // Device header
#include <string.h>

#define RFID_RX_SIZE 256u
#define RFID_PARTIAL_TIMEOUT_MS 50u
#define BEER_RX_SIZE 128u

/* USART1 中断只生产原始字节；主循环负责组帧、校验和解释。 */
static uint8_t rfid_rx_buffer[RFID_RX_SIZE];
static volatile uint16_t rfid_rx_head;
static volatile uint16_t rfid_rx_tail;
static volatile uint32_t rfid_rx_overflow_count;
static volatile uint32_t rfid_uart_error_count;
static volatile uint32_t rfid_stream_generation;
static uint32_t rfid_seen_generation;
static uint8_t rfid_parse_buffer[RFID_MAX_FRAME_SIZE];
static uint8_t rfid_parse_count;
static uint32_t rfid_last_byte_ms;
static RFID_Stats rfid_stats;

/* 单生产者（USART2 中断）、单消费者（主循环）的字节队列，留一格判满。 */
static uint8_t beer_rx_buffer[BEER_RX_SIZE];
static volatile uint16_t beer_rx_head;
static volatile uint16_t beer_rx_tail;
/* 可在调试器观察；满时丢弃新字节，不覆盖尚未读取的数据。 */
static volatile uint32_t beer_rx_overflow_count;
static volatile uint32_t beer_rx_error_count;

static void rfid_reset_receive(void) {
    rfid_rx_head = 0u;
    rfid_rx_tail = 0u;
    rfid_rx_overflow_count = 0u;
    rfid_uart_error_count = 0u;
    rfid_stream_generation = 0u;
    rfid_seen_generation = 0u;
    rfid_parse_count = 0u;
    rfid_last_byte_ms = 0u;
    memset(&rfid_stats, 0, sizeof(rfid_stats));
}

static uint8_t rfid_pop_byte(uint8_t *data) {
    uint16_t tail = rfid_rx_tail;

    if (tail == rfid_rx_head) {
        return 0u;
    }
    __DMB();
    *data = rfid_rx_buffer[tail];
    __DMB();
    rfid_rx_tail = (uint16_t)((tail + 1u) % RFID_RX_SIZE);
    return 1u;
}

static uint8_t rfid_sync_stream_loss(void) {
    uint32_t generation = rfid_stream_generation;

    if (generation == rfid_seen_generation) {
        return 0u;
    }
    /* 丢字节后不能把旧半包和后续字节拼接；只清软件队列，不读硬件 DR。 */
    rfid_parse_count = 0u;
    rfid_rx_tail = rfid_rx_head;
    __DMB();
    rfid_seen_generation = generation;
    ++rfid_stats.stream_resets;
    return 1u;
}

static void rfid_discard_prefix(uint8_t count) {
    if (count >= rfid_parse_count) {
        rfid_parse_count = 0u;
        return;
    }
    rfid_parse_count = (uint8_t)(rfid_parse_count - count);
    memmove(rfid_parse_buffer, &rfid_parse_buffer[count], rfid_parse_count);
}

static uint8_t rfid_decode_frame(RFID_Frame *frame, uint8_t length) {
    const uint8_t *raw = rfid_parse_buffer;
    uint16_t info_length = 0u;
    uint8_t has_block = 0u;

    /* 成功的 90/91 回包含两字节小端信息长度，再跟卡片信息。
       这里只根据长度定位数据，不把信息中的 0x56 硬编码成卡片类型。 */
    if (raw[4] == 0u && (raw[3] == 0x90u || raw[3] == 0x91u)) {
        if (length < 8u) {
            return 0u;
        }
        info_length = (uint16_t)((uint16_t)raw[5] | ((uint16_t)raw[6] << 8));
        if (raw[3] == 0x90u) {
            if ((uint32_t)info_length + 8u != length) {
                return 0u;
            }
        } else {
            if ((uint32_t)info_length + 8u + RFID_BLOCK_SIZE != length) {
                return 0u;
            }
            has_block = 1u;
        }
    }

    memset(frame, 0, sizeof(*frame));
    frame->raw_length = length;
    memcpy(frame->raw, raw, length);
    frame->address = raw[2];
    frame->type = raw[3];
    frame->status = raw[4];
    frame->card_info_length = info_length;
    frame->has_block = has_block;
    if (has_block != 0u) {
        memcpy(frame->block, &raw[7u + info_length], RFID_BLOCK_SIZE);
    }
    /* FE/FF 等错误只保留原始状态；AC/未知类型不当成旧的块数据就绪。 */
    return 1u;
}

static uint8_t rfid_take_buffered_frame(RFID_Frame *frame) {
    uint8_t length;
    uint8_t checksum;
    uint8_t i;

    while (rfid_parse_count != 0u) {
        if (rfid_parse_buffer[0] != 0x7Fu) {
            rfid_discard_prefix(1u);
            continue;
        }
        if (rfid_parse_count < 2u) {
            return 0u;
        }
        /* 已抓到的模块回包：7F | LEN | 数据(LEN-1字节) | XOR。
           LEN 至少包含地址、类型、状态、校验；无需额外尾部 7F。
           主机发送方向的 7F 双写，不在缺乏回包证据时套用到接收方向。 */
        if (rfid_parse_buffer[1] < 4u ||
            rfid_parse_buffer[1] > RFID_MAX_PAYLOAD_SIZE + 1u) {
            ++rfid_stats.length_errors;
            rfid_discard_prefix(1u);
            continue;
        }
        length = (uint8_t)(rfid_parse_buffer[1] + 2u);
        if (rfid_parse_count < length) {
            return 0u;
        }
        checksum = 0u;
        for (i = 1u; i < length; ++i) {
            checksum ^= rfid_parse_buffer[i];
        }
        if (checksum != 0u) {
            ++rfid_stats.checksum_errors;
            /* 只丢掉当前帧头，再扫描已有字节，尽量保留后面的有效帧。 */
            rfid_discard_prefix(1u);
            continue;
        }
        if (rfid_decode_frame(frame, length) == 0u) {
            ++rfid_stats.format_errors;
            rfid_discard_prefix(length);
            continue;
        }
        rfid_discard_prefix(length);
        return 1u;
    }
    return 0u;
}

uint8_t RFID_TryReadFrame(RFID_Frame *frame, uint32_t now_ms) {
    RFID_Frame candidate;
    uint8_t data;

    if (frame == 0) {
        return 0u;
    }
    (void)rfid_sync_stream_loss();
    for (;;) {
        if (rfid_take_buffered_frame(&candidate) != 0u) {
            if (rfid_sync_stream_loss() != 0u) {
                continue;
            }
            *frame = candidate;
            ++rfid_stats.valid_frames;
            return 1u;
        }
        if (rfid_pop_byte(&data) == 0u) {
            /* 先处理完队列，再检查未完成帧是否长期没有新字节。
               这是半包恢复超时，不是读块命令的响应超时。 */
            if (rfid_parse_count != 0u &&
                (uint32_t)(now_ms - rfid_last_byte_ms) >= RFID_PARTIAL_TIMEOUT_MS) {
                ++rfid_stats.timeouts;
                rfid_discard_prefix(1u);
                if (rfid_take_buffered_frame(&candidate) != 0u &&
                    rfid_sync_stream_loss() == 0u) {
                    *frame = candidate;
                    ++rfid_stats.valid_frames;
                    return 1u;
                }
                rfid_parse_count = 0u;
            }
            return 0u;
        }
        if (rfid_sync_stream_loss() != 0u) {
            continue;
        }
        if (rfid_parse_count >= sizeof(rfid_parse_buffer)) {
            ++rfid_stats.length_errors;
            rfid_parse_count = 0u;
        }
        rfid_parse_buffer[rfid_parse_count++] = data;
        rfid_last_byte_ms = now_ms;
    }
}

void RFID_GetStats(RFID_Stats *stats) {
    if (stats != 0) {
        *stats = rfid_stats;
        stats->rx_overflows = rfid_rx_overflow_count;
        stats->uart_errors = rfid_uart_error_count;
    }
}

static void LED_Init(void) {
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);

    GPIO_InitTypeDef GPIO_InitStruct;
    GPIO_InitStruct.GPIO_Pin = GPIO_Pin_8;
    GPIO_InitStruct.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOA, &GPIO_InitStruct);    

    GPIO_WriteBit(GPIOA, GPIO_Pin_8, Bit_SET); // 高电平灭
}

void ReadCardInit(void) {
    /* 原固件上电配置帧；USART1 先以 9600 发送，再切换到 115200。 */
    static const uint8_t init_frame[] = {
        0x7F, 0x0A, 0x00, 0x2C, 0x00, 0x01, 0xC2,
        0x00, 0x98, 0x24, 0x31, 0x68, 0x7F
    };
    uint32_t i;
    volatile uint32_t clear_status;
    GPIO_InitTypeDef GPIO_InitStruct;
    USART_InitTypeDef USART_InitStruct;
    NVIC_InitTypeDef NVIC_InitStruct;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_USART1, ENABLE);
    NVIC_DisableIRQ(USART1_IRQn);
    USART_DeInit(USART1);
    rfid_reset_receive();

	GPIO_InitStruct.GPIO_Mode = GPIO_Mode_IPU;
	GPIO_InitStruct.GPIO_Pin = GPIO_Pin_10; // RX
	GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
	GPIO_Init(GPIOA, &GPIO_InitStruct);
	GPIO_InitStruct.GPIO_Mode = GPIO_Mode_AF_PP;
	GPIO_InitStruct.GPIO_Pin = GPIO_Pin_9; // TX
	GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
	GPIO_Init(GPIOA, &GPIO_InitStruct);

    USART_StructInit(&USART_InitStruct);
    USART_InitStruct.USART_BaudRate = 9600;
    USART_InitStruct.USART_WordLength = USART_WordLength_8b;
    USART_InitStruct.USART_StopBits = USART_StopBits_1;
    USART_InitStruct.USART_Parity = USART_Parity_No;
    USART_InitStruct.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    USART_InitStruct.USART_Mode = USART_Mode_Rx | USART_Mode_Tx;
    USART_Init(USART1, &USART_InitStruct);
    USART_Cmd(USART1, ENABLE);

    /* 初始化期间使用轮询发送，不启用 TXE 发送中断。 */
    for (i = 0; i < sizeof(init_frame); ++i) {
        while (USART_GetFlagStatus(USART1, USART_FLAG_TXE) == RESET) {
        }
        USART_SendData(USART1, init_frame[i]);
    }
    /* TC 表示最后一个停止位也已发送完，之后才能改变波特率。 */
    while (USART_GetFlagStatus(USART1, USART_FLAG_TC) == RESET) {
    }

    USART_Cmd(USART1, DISABLE);
    USART_InitStruct.USART_BaudRate = 115200;
    USART_Init(USART1, &USART_InitStruct);

    /* 丢弃初始化阶段的残留接收数据，按 SR -> DR 清除 RXNE/ORE。 */
    clear_status = USART1->SR;
    clear_status = USART1->DR;
    (void)clear_status;
    NVIC_ClearPendingIRQ(USART1_IRQn);

    USART_ITConfig(USART1, USART_IT_TXE, DISABLE);
    USART_ITConfig(USART1, USART_IT_RXNE, ENABLE);
    USART_ITConfig(USART1, USART_IT_ERR, ENABLE);
    USART_Cmd(USART1, ENABLE);

    NVIC_InitStruct.NVIC_IRQChannel = USART1_IRQn;
    NVIC_InitStruct.NVIC_IRQChannelPreemptionPriority = 1;
    NVIC_InitStruct.NVIC_IRQChannelSubPriority = 1;
    NVIC_InitStruct.NVIC_IRQChannelCmd = ENABLE;
    NVIC_Init(&NVIC_InitStruct);
}

void USART1_IRQHandler(void) {
    uint32_t status = USART1->SR;
    uint32_t errors = status & (USART_FLAG_ORE | USART_FLAG_NE |
                                USART_FLAG_FE | USART_FLAG_PE);
    uint16_t next;
    uint8_t data;

    if ((status & USART_FLAG_RXNE) == 0u && errors == 0u) {
        return;
    }
    data = (uint8_t)USART1->DR; /* SR -> DR：清 RXNE 和错误标志。 */
    if (errors != 0u) {
        ++rfid_uart_error_count;
        ++rfid_stream_generation;
        return;
    }
    if ((status & USART_FLAG_RXNE) == 0u) {
        return;
    }
    next = (uint16_t)((rfid_rx_head + 1u) % RFID_RX_SIZE);
    if (next == rfid_rx_tail) {
        ++rfid_rx_overflow_count;
        ++rfid_stream_generation;
        return;
    }
    rfid_rx_buffer[rfid_rx_head] = data;
    __DMB();
    rfid_rx_head = next;
}

void Beer_init(void) { // usart2 9600 
    GPIO_InitTypeDef GPIO_InitStruct;
    USART_InitTypeDef USART_InitStruct;
    NVIC_InitTypeDef NVIC_InitStruct;
    volatile uint32_t clear_status;

    /* GPIOA 在 APB2，USART2 在 APB1；PA2 -> TTS RX，PA3 <- TTS TX。 */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_USART2, ENABLE);
    NVIC_DisableIRQ(USART2_IRQn);
    USART_DeInit(USART2);
    beer_rx_head = 0u;
    beer_rx_tail = 0u;
    beer_rx_overflow_count = 0u;
    beer_rx_error_count = 0u;

    GPIO_InitStruct.GPIO_Pin = GPIO_Pin_2;
    GPIO_InitStruct.GPIO_Mode = GPIO_Mode_AF_PP;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOA, &GPIO_InitStruct);

    GPIO_InitStruct.GPIO_Pin = GPIO_Pin_3;
    GPIO_InitStruct.GPIO_Mode = GPIO_Mode_IPU;
    GPIO_Init(GPIOA, &GPIO_InitStruct);

    USART_StructInit(&USART_InitStruct);
    USART_InitStruct.USART_BaudRate = 9600;
    USART_InitStruct.USART_WordLength = USART_WordLength_8b;
    USART_InitStruct.USART_StopBits = USART_StopBits_1;
    USART_InitStruct.USART_Parity = USART_Parity_No;
    USART_InitStruct.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    /* 主循环查询 TXE 后写一个字节；接收中断只缓存原始回复。 */
    USART_InitStruct.USART_Mode = USART_Mode_Tx | USART_Mode_Rx;
    USART_Init(USART2, &USART_InitStruct);

    /* TXE/TC 只查询标志，不开中断；没有发送队列时不能常开 TXE 中断。 */
    USART_ITConfig(USART2, USART_IT_TXE, DISABLE);
    USART_ITConfig(USART2, USART_IT_TC, DISABLE);
    USART_ITConfig(USART2, USART_IT_RXNE, DISABLE);
    USART_DMACmd(USART2, USART_DMAReq_Tx | USART_DMAReq_Rx, DISABLE);

    clear_status = USART2->SR;
    clear_status = USART2->DR;
    (void)clear_status;
    NVIC_ClearPendingIRQ(USART2_IRQn);
    USART_ITConfig(USART2, USART_IT_RXNE, ENABLE);
    USART_ITConfig(USART2, USART_IT_ERR, ENABLE);
    USART_Cmd(USART2, ENABLE);

    NVIC_InitStruct.NVIC_IRQChannel = USART2_IRQn;
    /* 低于 115200 波特率读卡器的 USART1 优先级。 */
    NVIC_InitStruct.NVIC_IRQChannelPreemptionPriority = 2;
    NVIC_InitStruct.NVIC_IRQChannelSubPriority = 0;
    NVIC_InitStruct.NVIC_IRQChannelCmd = ENABLE;
    NVIC_Init(&NVIC_InitStruct);

    /* 此处只配置串口。<S>3、<V>6、<I>0 及其启动延时由后续流程发送。 */
}

uint8_t Beer_TryReadByte(uint8_t *data) {
    uint16_t tail = beer_rx_tail;

    if (data == 0 || tail == beer_rx_head) {
        return 0u;
    }
    __DMB();
    *data = beer_rx_buffer[tail];
    __DMB();
    beer_rx_tail = (uint16_t)((tail + 1u) % BEER_RX_SIZE); // 还有fifo
    return 1u;
}

uint8_t Beer_TryWriteByte(uint8_t data) {
    if (USART_GetFlagStatus(USART2, USART_FLAG_TXE) == RESET) {
        return 0u;
    }
    USART_SendData(USART2, data);
    return 1u;
}

uint8_t Beer_TxComplete(void) {
    return USART_GetFlagStatus(USART2, USART_FLAG_TC) != RESET;
}

void USART2_IRQHandler(void) { // 对应那个发声黑匣子的
    uint32_t status = USART2->SR;
    uint32_t errors = status & (USART_FLAG_ORE | USART_FLAG_NE |
                                USART_FLAG_FE | USART_FLAG_PE);
    uint16_t next;
    uint8_t data;

    if ((status & USART_FLAG_RXNE) == 0u && errors == 0u) {
        return;
    }

    /* 先读 SR、再读 DR：取走数据，同时清 RXNE 及 ORE/NE/FE/PE。
       不要在此之后再手动清 RXNE，以免清掉刚到的下一字节。 */
    data = (uint8_t)USART2->DR;
    if (errors != 0u) {
        ++beer_rx_error_count;
    }
    if ((status & USART_FLAG_RXNE) == 0u ||
        (errors & (USART_FLAG_NE | USART_FLAG_FE | USART_FLAG_PE)) != 0u) {
        return;
    }
    /* 单独 ORE 表示已经丢过字节，但 DR 中先前的有效字节仍可保留。 */
    next = (uint16_t)((beer_rx_head + 1u) % BEER_RX_SIZE);
    if (next == beer_rx_tail) {
        ++beer_rx_overflow_count;
        return;
    }
    beer_rx_buffer[beer_rx_head] = data;
    __DMB();
    beer_rx_head = next;
}

/* 以下是应用状态机；ISR 不调用它，也不在中断里等读卡/播报。 */
typedef enum {
    RFID_APP_IDLE,
    RFID_APP_SEND_READ,
    RFID_APP_SENDING_READ,
    RFID_APP_WAIT_REPLY,
    RFID_APP_SEND_STOP
} rfid_app_state_t;

#define RFID_CARD_INFO_MAX (RFID_MAX_FRAME_SIZE - 8u)
static rfid_app_state_t rfid_app_state;
static RFID_Frame last_rfid_frame;
static RFID_AppStats rfid_app_stats;
static uint8_t rfid_card_info[RFID_CARD_INFO_MAX];
static uint16_t rfid_card_info_length;
static uint8_t rfid_card_valid;
static uint8_t rfid_read_block, rfid_read_attempts;
static uint32_t rfid_request_ms;
/* 一次只发一个短命令；复制并由主循环逐字节写 DR。 */
static uint8_t rfid_tx_wire[16];
static uint8_t rfid_tx_length, rfid_tx_offset;
static uint32_t point_led_started_ms;

static uint8_t rfid_tx_complete(void)
{
    return rfid_tx_offset == rfid_tx_length &&
           USART_GetFlagStatus(USART1, USART_FLAG_TC) != RESET;
}

static void rfid_tx_task(void)
{
    if (rfid_tx_offset < rfid_tx_length &&
        USART_GetFlagStatus(USART1, USART_FLAG_TXE) != RESET) {
        USART_SendData(USART1, rfid_tx_wire[rfid_tx_offset++]);
    }
}

static void rfid_queue_command(uint8_t stop, uint8_t block)
{
    uint8_t payload[5];
    uint8_t length, i;

    payload[0] = stop ? 0x03u : 0x04u;
    payload[1] = 0x00u;
    payload[2] = stop ? 0x10u : 0x11u;
    if (stop) {
        payload[3] = 0x13u;
        length = 4u;
    } else {
        payload[3] = block;
        payload[4] = (uint8_t)(0x04u ^ 0x11u ^ block);
        length = 5u;
    }
    rfid_tx_length = 0u;
    rfid_tx_offset = 0u;
    rfid_tx_wire[rfid_tx_length++] = 0x7Fu;
    /* 发送方向按旧固件转义 7F；不能套用到模块的回包解析。 */
    for (i = 0u; i < length; ++i) {
        rfid_tx_wire[rfid_tx_length++] = payload[i];
        if (payload[i] == 0x7Fu) {
            rfid_tx_wire[rfid_tx_length++] = 0x7Fu;
        }
    }
    rfid_tx_wire[rfid_tx_length++] = 0x7Fu;
}

static void point_led_write(uint8_t on)
{
    rfid_app_stats.led_on = on;
    GPIO_WriteBit(GPIOA, GPIO_Pin_8, on ? Bit_RESET : Bit_SET);
}

void RFID_AppInit(uint32_t now_ms)
{
    rfid_app_state = RFID_APP_IDLE;
    rfid_card_valid = 0u;
    rfid_card_info_length = 0u;
    rfid_read_block = 4u;
    rfid_read_attempts = 0u;
    rfid_request_ms = now_ms;
    rfid_tx_length = rfid_tx_offset = 0u;
    point_led_started_ms = now_ms;
    memset(&last_rfid_frame, 0, sizeof(last_rfid_frame));
    memset(&rfid_app_stats, 0, sizeof(rfid_app_stats));
    LED_Init();
    point_led_write(0u);
}

static void rfid_retry_or_stop(void)
{
    rfid_app_state = rfid_read_attempts < RFID_READ_MAX_ATTEMPTS ?
                     RFID_APP_SEND_READ : RFID_APP_SEND_STOP;
}

static void rfid_accept_text(const RFID_Frame *frame, uint32_t now_ms)
{
    uint8_t length = 0u;

    while (length < RFID_BLOCK_SIZE && frame->block[length] != 0u) {
        ++length;
    }
    if (length == 0u && rfid_read_block == 4u) {
        /* 保留旧固件空第 4 块时改读第 1 块的分支。 */
        rfid_read_block = 1u;
        rfid_read_attempts = 0u;
        rfid_app_state = RFID_APP_SEND_READ;
        return;
    }
    rfid_app_stats.last_text_length = length;
    memcpy(rfid_app_stats.last_text, frame->block, RFID_BLOCK_SIZE);
    if (length != 0u && Sound_QueueText(frame->block, length) == 0u) {
        ++rfid_app_stats.speech_queue_full;
    }
    ++rfid_app_stats.completed_cards;
    /* 每次有效点位读块完成都亮一次，与文字内容、语音队列是否已满无关。
       同卡去重由会话状态处理，重复上报不延长这一脉冲。 */
    point_led_started_ms = now_ms;
    point_led_write(1u);
    /* 只需要已经验证的文本块；不额外依赖第 5 块成功才播报第 4 块。 */
    rfid_app_state = RFID_APP_SEND_STOP;
}

static void rfid_handle_frame(const RFID_Frame *frame, uint32_t now_ms)
{
    uint8_t same_card;

    if (frame->address != 0u) {
        ++rfid_app_stats.ignored_responses;
        return;
    }
    if (frame->type == 0x90u && frame->status == 0u &&
        frame->card_info_length != 0u) {
        same_card = rfid_card_valid != 0u &&
                    frame->card_info_length == rfid_card_info_length &&
                    memcmp(&frame->raw[7], rfid_card_info, rfid_card_info_length) == 0;
        if (same_card) {
            return; /* 连续上报不重新读、不重复向 TTS 提交。 */
        }
        /* 新点位开始时先结束上一点的亮灯，读块成功后再独立触发。 */
        point_led_write(0u);
        rfid_card_valid = 1u;
        rfid_card_info_length = frame->card_info_length;
        memcpy(rfid_card_info, &frame->raw[7], rfid_card_info_length);
        rfid_read_block = 4u;
        rfid_read_attempts = 0u;
        rfid_app_state = RFID_APP_SEND_READ;
        return;
    }
    if (frame->type != 0x91u ||
        (rfid_app_state != RFID_APP_SENDING_READ &&
         rfid_app_state != RFID_APP_WAIT_REPLY)) {
        ++rfid_app_stats.ignored_responses;
        return;
    }
    rfid_app_stats.last_status = frame->status;
    if (frame->status != 0u) {
        ++rfid_app_stats.read_errors;
        rfid_retry_or_stop();
        return;
    }
    if (frame->has_block == 0u || frame->card_info_length != rfid_card_info_length ||
        memcmp(&frame->raw[7], rfid_card_info, rfid_card_info_length) != 0) {
        ++rfid_app_stats.ignored_responses;
        return;
    }
    rfid_accept_text(frame, now_ms);
}

void RFID_Task(uint32_t now_ms)
{
    while (RFID_TryReadFrame(&last_rfid_frame, now_ms) != 0u) {
        ++rfid_app_stats.received_frames;
        rfid_handle_frame(&last_rfid_frame, now_ms);
    }

    switch (rfid_app_state) {
    case RFID_APP_SEND_READ:
        if (rfid_tx_complete()) {
            rfid_queue_command(0u, rfid_read_block);
            ++rfid_read_attempts;
            ++rfid_app_stats.read_requests;
            rfid_app_state = RFID_APP_SENDING_READ;
        }
        break;
    case RFID_APP_SENDING_READ:
        if (rfid_tx_complete()) {
            rfid_request_ms = now_ms;
            rfid_app_state = RFID_APP_WAIT_REPLY;
        }
        break;
    case RFID_APP_WAIT_REPLY:
        if ((uint32_t)(now_ms - rfid_request_ms) >= RFID_REPLY_TIMEOUT_MS) {
            ++rfid_app_stats.read_timeouts;
            rfid_retry_or_stop();
        }
        break;
    case RFID_APP_SEND_STOP:
        if (rfid_tx_complete()) {
            rfid_queue_command(1u, 0u);
            rfid_app_state = RFID_APP_IDLE;
        }
        break;
    default:
        break;
    }
    rfid_tx_task();
    if (rfid_app_stats.led_on != 0u &&
        (uint32_t)(now_ms - point_led_started_ms) >= RFID_POINT_LED_ON_MS) {
        point_led_write(0u);
    }
}

void RFID_GetAppStats(RFID_AppStats *stats)
{
    if (stats != 0) {
        *stats = rfid_app_stats;
    }
}
