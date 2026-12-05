#include "myOutput_deal.h"

#define IAP_TRY_CNT 0x03      /* 重发次数 */
#define DEVICE_READY 0x00     /* 准备就绪 */
#define CRC_FAILSE 0xe1       /* CRC校验失败 */
#define DATA_LEN_ERROR 0xe2   /* 数据长度错误 */
#define FW_TYPE_ERROR 0xe3    /* 固件类型�?*/
#define FW_SIZE_ERROR 0xe4    /* 固件大小超限 */
#define FW_PACK_ERROR 0xe5    /* 分包大小超限 */
#define IAP_STATUS_ERROR 0xe6 /* 已经处于升级状态或者升级状态异�?*/
#define FLASH_ERROR 0xe7      /* flash错误 */
#define TRY_TIME_INTER 5000  /* 通讯重发间隔 */
#define WINDOW_SIZE 5
#define OTA_FIXED_PACK_SIZE 1024U
#define OTA_BYPASS_FILE_CHECKSUM 0 /* 联调临时关闭整包文件校验，完成测试后改为0 */

/* test分支状态输出: 左/右床睡姿 + 704点预处理原始数据。 */
#define TEST_STATUS_DATA_LEN      (2U + 704U)
#define TEST_STATUS_PAYLOAD_LEN   (4U + TEST_STATUS_DATA_LEN)
#define TEST_STATUS_RAW_OFFSET    6U

/* OTA联调已完成，暂时关闭OTA日志；保留宏调用便于后续重新开启。 */
/* #define OTA_LOG(fmt, ...) SEGGER_RTT_printf(0, "[OTA] " fmt "\r\n", ##__VA_ARGS__) */
#define OTA_LOG(...) do { } while (0)

/* IAP升级状�?*/
typedef enum
{
    IAP_IDLE_STATUS = 0,
    IAP_START_STATUS,
    IAP_REC_BIN,
    IAP_CHECK
} t_iap_status;

/* IAP升级数据结构 */
typedef struct
{
    t_iap_status step;             /* iap状�?*/
    rt_tick_t req_tick;            /* 通讯请求重发监控 */
    rt_tick_t iap_tick;            /* IAP全局监控 */
    unsigned char try_cnt;         /* 重试次数 */
    unsigned char sw_ver[3];       /* 软件版本 */
    unsigned short total_pack_num; /* 总包�?*/
    unsigned short pack_num;       /* 当前包数 */
    unsigned short pack_size;      /* 一包字节数 */
    unsigned int file_size;        /* BIN文件大小 */
    unsigned int file_crc;         /* 文件校验 */
    unsigned int total_time_out;   /* 升级整个过程超时时间 */
} t_iap;

static t_iap s_iap;

/* BIN文件特殊标识，防止错乱的BIN文件 */
const char iap_tag[] __attribute__((section(".iap_tag"))) = "OTA_TAG";
unsigned char UploadSrcMattressData[704] = {0};  /* 22x32矩阵尺寸 (2026-01-17) */

static ProtocolFrame resp;
static ProtocolFrame rx_frame;
static uint8_t first_flag = 0;
static uint8_t send_buf[1024];  /* 增大缓冲区以容纳704字节传感器数�?(2026-01-17) */
static uint8_t recv_buf[OUTPUT_RX_BUFFER_SIZE];
static uint16_t recv_len = 0;
static rt_tick_t count_tick = 0;
static rt_uint16_t seq_num = 0xffff;
static rt_uint32_t timeStamp = 0xffffffff;
static CommState comm_state = STATE_WAIT_RECV;
static rt_uint32_t Upload_Time = 6000; /* 上报间隔1分钟 (2026-03-23) */
static rt_tick_t start_tick = 0;
static unsigned char bin_file[2048];

static void build_test_status_payload(rt_uint8_t *payload)
{
    payload[0] = 0x02;
    payload[1] = 0x10;
    payload[2] = (rt_uint8_t)(TEST_STATUS_DATA_LEN & 0xFFU);
    payload[3] = (rt_uint8_t)(TEST_STATUS_DATA_LEN >> 8);
    payload[4] = g_posture_1; /* 左床睡姿：保持现有输出侧别映射 */
    payload[5] = g_posture_0; /* 右床睡姿：保持现有输出侧别映射 */
    rt_memcpy(payload + TEST_STATUS_RAW_OFFSET,
              UploadSrcMattressData,
              sizeof(UploadSrcMattressData));
}

/*------------------/-------------------/-------------------/------------------/
 * @brief   ��ȡ�����汾��
 * @param   none
 * @return  none.
 * @note    none
/-------------------/-------------------/-------------------/-----------------*/
static void encode_region_presence(rt_uint8_t *payload, const uint8_t *regions, uint8_t count)
{
    uint8_t i;

    if (!payload) {
        return;
    }

    payload[0] = 0xFF;
    payload[1] = 0xFF;
    payload[2] = 0xFF;
    payload[3] = 0xFF;

    if (!regions) {
        return;
    }

    for (i = 0; i < count && i < 4; i++) {
        uint8_t region = regions[i];
        if (region >= 1 && region <= 4) {
            payload[region - 1] = 0x01;
        }
    }
}

static uint8_t encode_leg_status_for_output(uint8_t posture, uint8_t raw_leg_status)
{
    if (posture == 0xFF || posture == 0 || raw_leg_status == 0xFF) {
        return 0xFF;
    }

    /* 当前分类器根据睡姿条件化: 平躺(0=并腿,1=分腿), 侧卧(0=并腿,1=抬腿) (2026-03-30) */
    if (posture == 1) {
        return raw_leg_status ? 2 : 1;
    }

    if (posture == 2 || posture == 3) {
        return raw_leg_status ? 3 : 1;
    }

    return 0xFF;
}

static int get_sw_version(unsigned char *version)
{
    int major, minor, patch;

    if (sscanf(Project_Version, "V%d.%d.%d", &major, &minor, &patch) == 3)
    {
        version[0] = major;
        version[1] = minor;
        version[2] = patch;
        return 1;
    }

    return -1;
}

/*------------------/-------------------/-------------------/------------------/
<<<<<<< HEAD
 * @brief   查找众数
 * @param   none
 * @return  none.
 * @note    none
/-------------------/-------------------/-------------------/-----------------*/
unsigned char find_most_value(unsigned char *arr, unsigned int len)
{
    unsigned char value;
    unsigned char num, max_num = 0;
    unsigned int i, j;

    for (i = 0; i < len; i++)
    {
        num = 0;
        for (j = 0; j < len; j++)
        {
            if (arr[i] == arr[j])
            {
                num++;
            }
        }
        if (num > max_num)
        {
            max_num = num;
            value = arr[i];
        }
    }

    return value;
}

#if 0
/*------------------/-------------------/-------------------/------------------/
 * @brief   计算平均�?
 * @param   none
 * @return  none.
 * @note    none
/-------------------/-------------------/-------------------/-----------------*/
static unsigned char calc_avg(unsigned char *arr, unsigned int len)
{
    double sum = 0;
    unsigned int cnt = 0;

    for (int i = 0; i < len; i++)
    {
        if (arr[i] != 0xFF)
        {
            sum += arr[i];
            cnt++;
        }
    }

    if (cnt)
    {
        sum /= cnt;
        sum += 0.5;
    }
    else
    {
        return 0xFF;
    }

    return ((unsigned char)sum);
}
#endif

/*------------------/-------------------/-------------------/------------------/
 * @brief   状态上传（包含704字节实时预处理传感器数据�?
 * @param   none
 * @return  none.
 * @note    MCMD:0x02, SCMD:0x11
 *          payload结构: 28字节状态数�?+ 704字节传感器数�?= 732字节
 *          (2026-01-17)
 *          暂时未使用，保留用于未来功能扩展 (2026-02-24)
/-------------------/-------------------/-------------------/-----------------*/
#if 1/* 暂时禁用，保留用于未来功能扩�?(2026-02-24) */
/* 头部气囊按性别、身高档和睡姿独立标定，实现在 myEdge_ai_app.c。 */
extern uint8_t Get_Head_Airbag_Target(uint8_t gender, uint8_t height_cm, uint8_t posture);

static void Apply_Head_Airbag_Target(uint8_t *airbag, uint8_t gender,
                                    uint8_t height_cm, uint8_t posture)
{
    uint8_t target = Get_Head_Airbag_Target(gender, height_cm, posture);
    if (airbag != RT_NULL && target != 0xFF) {
        airbag[0] = target;
    }
}

static void upload_StatusPackage(void)
{
    /* 气囊配置缓存 (2026-08-27) */
    static uint8_t s_airbag_left[9]  = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    static uint8_t s_airbag_right[9] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};

    g_posture_changed = 0;

    /* 计算新气囊配置到临时缓冲区 (2026-08-27) */
    uint8_t new_airbag_left[9]  = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    uint8_t new_airbag_right[9] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};

    if (g_user_bmi.height_left > 0 && g_user_bmi.weight_left > 0) {
        BMI_Category bmi_left = Get_BMI_Category(g_user_bmi.weight_left, g_user_bmi.height_left);
        Get_Airbag_Profile(bmi_left, g_posture_0, g_user_bmi.softness_left, new_airbag_left);
        Apply_Head_Airbag_Target(new_airbag_left, g_user_bmi.gender_left,
                                 g_user_bmi.height_left, g_posture_0);
    } else {
        Get_Default_Airbag_Profile(g_posture_0, new_airbag_left);
    }
    if (g_butt_count_0 > 0) {
        Adjust_Airbag_By_Butt_Position(new_airbag_left, g_butt_regions_0, g_butt_count_0, 1, g_posture_0);
    }

    if (g_user_bmi.height_right > 0 && g_user_bmi.weight_right > 0) {
        BMI_Category bmi_right = Get_BMI_Category(g_user_bmi.weight_right, g_user_bmi.height_right);
        Get_Airbag_Profile(bmi_right, g_posture_1, g_user_bmi.softness_right, new_airbag_right);
        Apply_Head_Airbag_Target(new_airbag_right, g_user_bmi.gender_right,
                                 g_user_bmi.height_right, g_posture_1);
    } else {
        Get_Default_Airbag_Profile(g_posture_1, new_airbag_right);
    }
    if (g_butt_count_1 > 0) {
        Adjust_Airbag_By_Butt_Position(new_airbag_right, g_butt_regions_1, g_butt_count_1, 0, g_posture_1);
    }

    /* 每次重算都打印，便于区分“睡姿无效导致全FF”和“配置未发生变化”。 */
    SEGGER_RTT_printf(0,
                      "[AIRBAG] L cat=%d posture=%d pref=%d values="
                      "%d,%d,%d,%d,%d,%d,%d,%d,%d\r\n",
                      (int)Get_BMI_Category(g_user_bmi.weight_left, g_user_bmi.height_left),
                      (int)g_posture_0, (int)g_user_bmi.softness_left,
                      (int)new_airbag_left[0], (int)new_airbag_left[1],
                      (int)new_airbag_left[2], (int)new_airbag_left[3],
                      (int)new_airbag_left[4], (int)new_airbag_left[5],
                      (int)new_airbag_left[6], (int)new_airbag_left[7],
                      (int)new_airbag_left[8]);
    SEGGER_RTT_printf(0,
                      "[AIRBAG] R cat=%d posture=%d pref=%d values="
                      "%d,%d,%d,%d,%d,%d,%d,%d,%d\r\n",
                      (int)Get_BMI_Category(g_user_bmi.weight_right, g_user_bmi.height_right),
                      (int)g_posture_1, (int)g_user_bmi.softness_right,
                      (int)new_airbag_right[0], (int)new_airbag_right[1],
                      (int)new_airbag_right[2], (int)new_airbag_right[3],
                      (int)new_airbag_right[4], (int)new_airbag_right[5],
                      (int)new_airbag_right[6], (int)new_airbag_right[7],
                      (int)new_airbag_right[8]);

    /* 任一气囊值变化都更新缓存，避免第0字节相同而其余配置变化被忽略。 */
    if (rt_memcmp(new_airbag_left, s_airbag_left, 9) != 0 ||
        rt_memcmp(new_airbag_right, s_airbag_right, 9) != 0) {
        rt_memcpy(s_airbag_left,  new_airbag_left,  9);
        rt_memcpy(s_airbag_right, new_airbag_right, 9);
    }
    rt_uint8_t payload[TEST_STATUS_PAYLOAD_LEN] = {0};
    rt_uint8_t output_frame_ctrl = FRAME_CTL_TYPE_ACK;

    payload[4]  = g_posture_1;   /* 左床睡姿：输出位与内部侧别交换 */
    payload[14] = g_posture_0;   /* 右床睡姿：输出位与内部侧别交换 */

    payload[5]  = encode_leg_status_for_output(g_posture_1, g_leg_status_1);
    payload[15] = encode_leg_status_for_output(g_posture_0, g_leg_status_0);
    encode_region_presence(payload + 6,  g_butt_regions_1, g_butt_count_1);
    encode_region_presence(payload + 10, g_knee_regions_1, g_knee_count_1);
    encode_region_presence(payload + 16, g_butt_regions_0, g_butt_count_0);
    encode_region_presence(payload + 20, g_knee_regions_0, g_knee_count_0);

    /* 发送气囊控制命令 (2026-08-27) */
    rt_memcpy(payload + 24, s_airbag_right, 9);
    rt_memcpy(payload + 33, s_airbag_left,  9);

    /* test输出仅保留左右床睡姿，并追加当前704点原始矩阵。 */
    build_test_status_payload(payload);

    output_frame_ctrl |= FRAME_CTL_CRC_EN;
    Protocol_BuildFrame(&resp, output_frame_ctrl, seq_num++, timeStamp,
                        payload, sizeof(payload), true);
    Protocol_SerializeFrame(send_buf, sizeof(send_buf), &resp);
    HAL_UART_Transmit(&huart3, send_buf, 12 + sizeof(payload) + 4, 100);
    rt_kprintf("\n------------------------------------------------------------------------\n");
    hex_dump_simple(send_buf, 12 + sizeof(payload) + 4);
    rt_kprintf("\n------------------------------------------------------------------------\n");
}
#endif  /* 结束upload_StatusPackage函数的条件编�?(2026-02-24) */

/*------------------/-------------------/-------------------/------------------/
 * @brief   iap结果上报
 * @param   none
 * @return  none.
 * @note    none
/-------------------/-------------------/-------------------/-----------------*/
static void iap_result_report(unsigned char r)
{
    unsigned char payload[9] = {0xF0, 0xA3, 0x05, 0x00};
    unsigned char output_frame_ctrl = FRAME_CTL_TYPE_ACK;

    (void)r; /* OTA_LOG 关闭时仍明确标记参数已使用。 */

    OTA_LOG("result report: result=0x%02X, rx_seq=%u, crc=%u", r,
            (unsigned)rx_frame.seq_num, (unsigned)rx_frame.crc_enabled);
    payload[4] = 6;

    get_sw_version(payload + 6);
    if (rx_frame.crc_enabled)
    {
        output_frame_ctrl |= FRAME_CTL_CRC_EN;
    }

    Protocol_BuildFrame(&resp, output_frame_ctrl, rx_frame.seq_num, timeStamp, payload, sizeof(payload), true);
    /* 发送数�?(2026-02-24) */
    Protocol_SerializeFrame(send_buf, sizeof(send_buf), &resp);
    HAL_UART_Transmit(&huart3, send_buf, 12 + sizeof(payload) + 4, 100);
    OTA_LOG("result report sent: payload=F0 A3 status=0x%02X (result_code=0x%02X)",
            payload[4], r);
    // hex_dump_simple(send_buf, 8 + sizeof(payload) + 2);
}

/*------------------/-------------------/-------------------/------------------/
 * @brief   状态机
 * @param   none
 * @return  none.
 * @note    none
/-------------------/-------------------/-------------------/-----------------*/
static void comm_state_machine_run(void)
{
    rt_uint32_t e;

    switch (comm_state)
    {
    case STATE_WAIT_RECV:
    {
        if (rt_event_recv(&output_uart_rx_event, 0x01, RT_EVENT_FLAG_OR | RT_EVENT_FLAG_CLEAR, 100, &e) == RT_EOK)
        {
            static unsigned char s_fifo[2500] = {0};
            static unsigned int s_pos = 0;

            /* 控制盒接口接收数据只打印前40字节，完整数据仍正常进入FIFO解析。 */
            {
                unsigned short log_len = output_uart_rx_len > 40 ? 40 : output_uart_rx_len;
                OTA_LOG("controller RX raw: len=%u, print_len=%u%s",
                        (unsigned)output_uart_rx_len, (unsigned)log_len,
                        output_uart_rx_len > 40 ? " (truncated)" : "");
                hex_dump_simple((const void *)output_uart_rx_buffer, log_len);
            }
            if(s_pos + output_uart_rx_len > sizeof(s_fifo))
            {
                s_pos = 0;
            }

            rt_memcpy(s_fifo + s_pos, (const uint8_t *)output_uart_rx_buffer, output_uart_rx_len);
            rt_memset((uint8_t *)output_uart_rx_buffer, 0, sizeof(output_uart_rx_buffer));

            s_pos += output_uart_rx_len;
            OTA_LOG("FIFO: s_pos=%u, first 32 bytes:", (unsigned)s_pos);
            if (s_pos >= 32) {
                hex_dump_simple((const void *)s_fifo, 32);
            } else if (s_pos > 0) {
                hex_dump_simple((const void *)s_fifo, s_pos);
            }

            /* s_pos < 2时不足以构成合法帧头，跳过解析防止无符号下溢 (2026-07-27) */
            if (s_pos < 2) break;
            {
                unsigned int i;
                for (i = 0; i < s_pos - 1; i++)
                {
                    int temp_len = Protocol_ParseFrame(s_fifo + i, s_pos - i, &rx_frame);

                    if (temp_len < 0)
                    {
                    OTA_LOG("parse failed at offset %u", i);
                    continue;
                }
                else if (temp_len == 0)
                {
                    OTA_LOG("parse need more data at offset %u, remaining=%u", i, s_pos - i);
                    rt_memmove(s_fifo, s_fifo + i, s_pos - i);
                    s_pos -= i;
                    return;
                }
                else
                {
                    OTA_LOG("parse success at offset %u, frame_len=%d", i, temp_len);
                    rt_memcpy(recv_buf, s_fifo + i, temp_len);
                    rt_memmove(s_fifo, s_fifo + i + temp_len, s_pos - i - temp_len);
                    s_pos -= (i + temp_len);
					recv_len = temp_len;
                    comm_state = STATE_PARSE_FRAME;
                    OTA_LOG("state -> PARSE_FRAME");
                    return;
                }
            }
            }

            s_fifo[0] = s_fifo[s_pos - 1];
            s_pos = 1;
        }
        break;
    }

    case STATE_PARSE_FRAME:
    {
        OTA_LOG("STATE_PARSE_FRAME: recv_len=%u", (unsigned)recv_len);
        if (Protocol_ParseFrame(recv_buf, recv_len, &rx_frame) > 0)
        {
            rt_kprintf("Parse Data Done...\n");
            OTA_LOG("frame received: len=%u ack=%u need_ack=%u seq=%u payload_len=%u cmd=%02X/%02X",
                    (unsigned)recv_len, (unsigned)rx_frame.is_ack,
                    (unsigned)rx_frame.need_ack, (unsigned)rx_frame.seq_num,
                    (unsigned)rx_frame.payload_len,
                    rx_frame.payload_len > 0 ? rx_frame.payload[0] : 0,
                    rx_frame.payload_len > 1 ? rx_frame.payload[1] : 0);
            /* 兼容部分控制盒：OTA数据包响应可能未置ACK位，但仍按F0/02处理。 */
            if (rx_frame.is_ack ||
                (rx_frame.payload_len >= 2 &&
                 rx_frame.payload[0] == 0xF0 && rx_frame.payload[1] == 0x02 &&
                 s_iap.iap_tick != 0))
            {
                if (!rx_frame.is_ack)
                {
                    OTA_LOG("F0/02 received without ACK flag; compatibility mode enabled");
                }
                uint8_t mcmd = rx_frame.payload[0];
                uint8_t scmd = rx_frame.payload[1];

                if ((mcmd == 0xF0) && (scmd == 0x02))
                {
                    /* F0/02格式：F0 02 + 2字节包号 + 2字节包长 + 数据，无status/cmd_len字段。 */
                    if (rx_frame.payload_len < 6)
                    {
                        OTA_LOG("F0/02 invalid: payload too short=%u", (unsigned)rx_frame.payload_len);
                        comm_state = STATE_WAIT_RECV;
                        break;
                    }

                    unsigned char status = 0;
                    unsigned short pack_no = ((unsigned short)rx_frame.payload[2] << 8) | rx_frame.payload[3];
                    unsigned short pack_size = ((unsigned short)rx_frame.payload[4] << 8) | rx_frame.payload[5];
                    unsigned short data_offset = 6;

                    if (rx_frame.payload_len != (uint16_t)(6U + pack_size))
                    {
                        OTA_LOG("F0/02 invalid length: payload_len=%u expected=%u (pack_size=%u); check controller format",
                                (unsigned)rx_frame.payload_len, (unsigned)(6U + pack_size),
                                (unsigned)pack_size);
                        comm_state = STATE_WAIT_RECV;
                        break;
                    }

                    OTA_LOG("F0/02 packet: pack_no=%u pack_size=%u data_offset=%u expected_no=%u expected_size=%u step=%u",
                            (unsigned)pack_no,
                            (unsigned)pack_size, (unsigned)data_offset,
                            (unsigned)s_iap.pack_num,
                            (unsigned)s_iap.pack_size, (unsigned)s_iap.step);

                    if ((s_iap.step != IAP_START_STATUS) && (s_iap.step != IAP_REC_BIN))
                    {
                        OTA_LOG("F0/02 status error: current step=%u", (unsigned)s_iap.step);
                        status++;
                    }

                    SEGGER_RTT_printf(0, "pack num:%d, receive pack num:%d\r\n", s_iap.pack_num, pack_no);
                    /* 包号比对 */
                    if (pack_no != s_iap.pack_num)
                    {
                        OTA_LOG("packet number error");
                        status++;
                    }

                    SEGGER_RTT_printf(0, "pack size:%d, receive pack size:%d\r\n", s_iap.pack_size, pack_size);
                    if (pack_no < s_iap.total_pack_num)
                    {
                        if (pack_size != s_iap.pack_size)
                        {
                            OTA_LOG("packet size mismatch against configured size");
                            status++;
                        }
                    }
                    else
                    {
                        /* 用uint32_t中间变量防止乘法结果被截断到16位 (2026-07-27) */
                        uint32_t already_sent = (uint32_t)(s_iap.total_pack_num - 1) * s_iap.pack_size;
                        unsigned short temp_len = (unsigned short)(s_iap.file_size - already_sent);
                        SEGGER_RTT_printf(0, "pack size:%d, receive pack size:%d\r\n", temp_len, pack_size);
                        if (pack_size != temp_len)
                        {
                            // 这里temp_len最好是四的整数�?
                            OTA_LOG("last packet size mismatch");
                            status++;
                        }
                    }

                    if (status)
                    {
                        OTA_LOG("F0/02 ack format error");
                        rt_memset((unsigned char *)&s_iap, 0, sizeof(s_iap));
                        // 上报失败
                        OTA_LOG("F0/02 validation failed, aborting OTA");
                        iap_result_report(4);
                    }
                    else
                    {
                        /* 防止非四字节对齐 */
                        rt_memcpy(bin_file, rx_frame.payload + data_offset, pack_size);

                        /* 写FLASH */
                        OTA_LOG("writing packet %u/%u to flash addr=0x%08X size=%u",
                                (unsigned)pack_no, (unsigned)s_iap.total_pack_num,
                                (unsigned)(BIN_ADDR + (pack_no - 1) * s_iap.pack_size),
                                (unsigned)pack_size);
                        bin_flash_write(BIN_ADDR + (pack_no - 1) * s_iap.pack_size, (unsigned int *)bin_file, pack_size);
                        OTA_LOG("packet %u flash write done", (unsigned)pack_no);

                        /* 最后一�?*/
                        if (s_iap.pack_num == s_iap.total_pack_num)
                        {
                            unsigned int cs = 0;
                            unsigned int i;

                            for (i = 0; i < s_iap.file_size; i++)
                            {
                                cs += *(unsigned char *)(BIN_ADDR + i);
                            }

                            OTA_LOG("file checksum calculated=0x%08X expected=0x%08X",
                                    (unsigned)cs, (unsigned)s_iap.file_crc);

                            /* 联调阶段临时跳过文件整体校验；协议帧CRC仍正常校验。 */
#if OTA_BYPASS_FILE_CHECKSUM
                            if (cs != s_iap.file_crc)
                            {
                                OTA_LOG("file checksum mismatch ignored for test: calculated=0x%08X expected=0x%08X", cs, s_iap.file_crc);
                            }
#endif
                            if ((cs != s_iap.file_crc) && !OTA_BYPASS_FILE_CHECKSUM)
                            {
                                OTA_LOG("file checksum error: calculated=0x%08X expected=0x%08X", cs, s_iap.file_crc);
                                iap_result_report(4);
                                rt_memset((unsigned char *)&s_iap, 0, sizeof(s_iap));
                            }
                            else
                            {
                                if (memcmp(iap_tag, (unsigned char *)(((unsigned int)iap_tag) - APP_ADDR + BIN_ADDR), strlen(iap_tag)))
                                {
                                    OTA_LOG("OTA tag check failed");
                                    iap_result_report(4); // bin文件错乱
                                }
                                else
                                {
                                    t_flash_data flash_data;

                                    OTA_LOG("tag check passed; preparing boot flag and reset");
                                    STM_Flash_Read(DATA_ADDR, (unsigned int *)&flash_data, sizeof(flash_data));
                                    flash_data.flag = INTO_BOOT_FLASH;
                                    rt_memcpy(flash_data.version, s_iap.sw_ver, 3);
                                    data_flash_write(DATA_ADDR, (unsigned char *)&flash_data, sizeof(flash_data));
                                    OTA_LOG("boot flag written: INTO_BOOT_FLASH, version=%u.%u.%u; system reset",
                                            s_iap.sw_ver[0], s_iap.sw_ver[1], s_iap.sw_ver[2]);
                                    NVIC_SystemReset();
                                }
                            }
                        }
                        else
                        {
                            s_iap.try_cnt = IAP_TRY_CNT;
                            s_iap.pack_num++;
                            s_iap.req_tick = rt_tick_get_millisecond() - TRY_TIME_INTER;
                            OTA_LOG("packet accepted; advancing to packet %u", (unsigned)s_iap.pack_num);
                        }
                    }
                }
                // rt_kprintf("[ACK] Frame received. SEQ=%d\n", rx_frame.seq_num);
                comm_state = STATE_BACK_WAIT;
            }
            else
            {
                // �?ACK，跳转执行命�?
                comm_state = STATE_HANDLE_CMD;
            }
        }
        else
        {
            OTA_LOG("frame parse failed: recv_len=%u", (unsigned)recv_len);
            comm_state = STATE_BACK_WAIT;
        }
        break;
    }

    case STATE_HANDLE_CMD:
    {
        uint8_t mcmd = rx_frame.payload[0];
        uint8_t scmd = rx_frame.payload[1];

        // 软件版本读取命令
        if (mcmd == 0x02 && scmd == 0x12)
        {
            uint8_t output_frame_ctrl = FRAME_CTL_TYPE_ACK;
            uint16_t rx_data_len_12 = (uint16_t)rx_frame.payload[2] | ((uint16_t)rx_frame.payload[3] << 8);  /* data_len 小端�?(2026-03-10) */
            (void)rx_data_len_12;
            uint8_t payload[8] = {0x02, 0x12, 0x04, 0x00, 0x00};

            get_sw_version(payload + 5);
            if (rx_frame.need_ack)
            {
                if (rx_frame.crc_enabled)
                {
                    output_frame_ctrl |= FRAME_CTL_CRC_EN;
                }
                    
                Protocol_BuildFrame(&resp,
                                    output_frame_ctrl,
                                    rx_frame.seq_num,
                                    timeStamp,
                                    payload,
                                    sizeof(payload),
                                    true);
                // 发�?数据
                Protocol_SerializeFrame(send_buf, sizeof(send_buf), &resp);
                HAL_UART_Transmit(&huart3, send_buf, 12 + sizeof(payload) + 4, 100);
                // hex_dump_simple(send_buf, 8 + sizeof(payload) + 2);
            }
        }
        // 状态上�?
        else if (mcmd == 0x02 && scmd == 0x10)
        {
           rt_uint8_t payload[TEST_STATUS_PAYLOAD_LEN] = {0};
           rt_uint8_t output_frame_ctrl = FRAME_CTL_TYPE_ACK;

            uint16_t rx_data_len = (uint16_t)rx_frame.payload[2] | ((uint16_t)rx_frame.payload[3] << 8);  /* CMD_DATA���ȣ�С���� (2026-03-10) */
            unsigned char run_status = (rx_data_len >= 1) ? rx_frame.payload[4] : 0;  /* ����״̬��0������1�쳣 (2026-03-10) */
            unsigned char cmd        = (rx_data_len >= 2) ? rx_frame.payload[5] : 1;  /* �����֣�Ĭ������״̬�ϱ� (2026-03-10) */
            (void)run_status;
            (void)cmd;

            payload[4] = g_posture_1;


            payload[14] = g_posture_0;


            /* ��������������Ȳ����β���ϥ��״̬ (2026-03-01) */
            payload[5] = encode_leg_status_for_output(g_posture_1, g_leg_status_1);
            payload[15] = encode_leg_status_for_output(g_posture_0, g_leg_status_0);
            encode_region_presence(payload + 6, g_butt_regions_1, g_butt_count_1);
            encode_region_presence(payload + 10, g_knee_regions_1, g_knee_count_1);
            encode_region_presence(payload + 16, g_butt_regions_0, g_butt_count_0);
            encode_region_presence(payload + 20, g_knee_regions_0, g_knee_count_0);

            if (g_user_bmi.height_left > 0 && g_user_bmi.weight_left > 0) {
                /* 有BMI信息，使用完整计�?*/
                BMI_Category bmi_left = Get_BMI_Category(g_user_bmi.weight_left, g_user_bmi.height_left);
                Get_Airbag_Profile(bmi_left, g_posture_0, g_user_bmi.softness_left, payload + 33);
                Apply_Head_Airbag_Target(payload + 33, g_user_bmi.gender_left,
                                         g_user_bmi.height_left, g_posture_0);
            } else {
                /* 无BMI信息，使用默认配�?*/
                Get_Default_Airbag_Profile(g_posture_0, payload + 33);
            }

            /* 根据臀部位置进一步调整左床气�?(2026-03-01) */
            if (g_butt_count_0 > 0) {
                Adjust_Airbag_By_Butt_Position(payload + 33, g_butt_regions_0, g_butt_count_0, 1, g_posture_0);
            }

            /* 计算右床气囊调节�?(2026-03-01) */
            if (g_user_bmi.height_right > 0 && g_user_bmi.weight_right > 0) {
                /* 有BMI信息，使用完整计�?*/
                BMI_Category bmi_right = Get_BMI_Category(g_user_bmi.weight_right, g_user_bmi.height_right);
                Get_Airbag_Profile(bmi_right, g_posture_1, g_user_bmi.softness_right, payload + 24);
                Apply_Head_Airbag_Target(payload + 24, g_user_bmi.gender_right,
                                         g_user_bmi.height_right, g_posture_1);
            } else {
                /* 无BMI信息，使用默认配�?*/
                Get_Default_Airbag_Profile(g_posture_1, payload + 24);
            }

            /* 根据臀部位置进一步调整右床气�?(2026-03-01) */
            if (g_butt_count_1 > 0) {
                Adjust_Airbag_By_Butt_Position(payload + 24, g_butt_regions_1, g_butt_count_1, 0, g_posture_1);
            }

            /* 查询应答使用与主动上报相同的test输出格式。 */
            build_test_status_payload(payload);

            if (rx_frame.need_ack)
            {
                if (rx_frame.crc_enabled)
                    output_frame_ctrl |= FRAME_CTL_CRC_EN;
                Protocol_BuildFrame(&resp,
                                    output_frame_ctrl,
                                    rx_frame.seq_num,
                                    timeStamp,
                                    payload,
                                    sizeof(payload),
                                    true);
                // 发�?数据
                Protocol_SerializeFrame(send_buf, sizeof(send_buf), &resp);
                HAL_UART_Transmit(&huart3, send_buf, 12 + sizeof(payload) + 4, 100);
                // hex_dump_simple(send_buf, 8 + sizeof(payload) + 2);
            }
        }
		else if ((mcmd == 0x30) && (scmd == 0x17)) /* 用户信息下发 (2026-02-25) */
		{
		    SEGGER_RTT_WriteString(0, "ENTER 30/17\r\n");
		    SEGGER_RTT_printf(0, "30/17 RX frame (%u bytes):\r\n", (unsigned)recv_len);
		    hex_dump_simple(recv_buf, recv_len);
		    rt_uint8_t output_frame_ctrl = FRAME_CTL_TYPE_ACK;
            rt_uint8_t payload[5] = {0x30, 0x17, 0x01, 0x00, 0x00};

			/* payload: 30 17 + data_len(2B) + 右/左用户各4B信息。
			 * 本帧不含设备编号，用户字段从 payload[4] 开始；
			 * 上位机先发右侧、再发左侧；每侧字段顺序：性别、身高、体重、偏好。 */
			if (rx_frame.payload_len >= 12u)
			{
				BMI_Category bmi_left;
				BMI_Category bmi_right;
				float height_left_m;
				float height_right_m;
				float bmi_value_left;
				float bmi_value_right;

				g_user_bmi.gender_right = rx_frame.payload[4];      /* 第一组：右侧用户性别 */
				g_user_bmi.height_right = rx_frame.payload[5];      /* 第一组：右侧用户身高 (cm) */
				g_user_bmi.weight_right = rx_frame.payload[6];      /* 第一组：右侧用户体重 (kg) */
				g_user_bmi.softness_right = rx_frame.payload[7];    /* 第一组：右侧用户床垫偏好 (0-100) */
				g_user_bmi.gender_left = rx_frame.payload[8];       /* 第二组：左侧用户性别 */
				g_user_bmi.height_left = rx_frame.payload[9];       /* 第二组：左侧用户身高 (cm) */
				g_user_bmi.weight_left = rx_frame.payload[10];      /* 第二组：左侧用户体重 (kg) */
				g_user_bmi.softness_left = rx_frame.payload[11];    /* 第二组：左侧用户床垫偏好 (0-100) */

				bmi_left = Get_BMI_Category(g_user_bmi.weight_left, g_user_bmi.height_left);
				bmi_right = Get_BMI_Category(g_user_bmi.weight_right, g_user_bmi.height_right);
				height_left_m = (float)g_user_bmi.height_left / 100.0f;
				height_right_m = (float)g_user_bmi.height_right / 100.0f;
				bmi_value_left = (height_left_m > 0.0f) ?
				    ((float)g_user_bmi.weight_left / (height_left_m * height_left_m)) : 0.0f;
				bmi_value_right = (height_right_m > 0.0f) ?
				    ((float)g_user_bmi.weight_right / (height_right_m * height_right_m)) : 0.0f;

				SEGGER_RTT_printf(0,
				    "BMI calculated - Left: %d.%02d cat=%d, Right: %d.%02d cat=%d\r\n",
				    (int)bmi_value_left,
				    (int)(bmi_value_left * 100.0f) % 100,
				    (int)bmi_left,
				    (int)bmi_value_right,
				    (int)(bmi_value_right * 100.0f) % 100,
				    (int)bmi_right);

				/* 新BMI/偏好到达后立即重新生成并发送气囊调节配置。 */
				g_posture_changed = 1u;
			}
			else
			{
				SEGGER_RTT_printf(0, "30/17 invalid payload_len=%u, expected >=12\r\n",
				                  (unsigned)rx_frame.payload_len);
			}

			SEGGER_RTT_printf(0, "BMI Info - Left: G=%d H=%dcm W=%dkg S=%d, Right: G=%d H=%dcm W=%dkg S=%d\r\n",
			                  g_user_bmi.gender_left, g_user_bmi.height_left,
			                  g_user_bmi.weight_left, g_user_bmi.softness_left,
			                  g_user_bmi.gender_right, g_user_bmi.height_right,
			                  g_user_bmi.weight_right, g_user_bmi.softness_right);

			if (rx_frame.need_ack)
            {
                if (rx_frame.crc_enabled)
				{
                    output_frame_ctrl |= FRAME_CTL_CRC_EN;
				}

                Protocol_BuildFrame(&resp,
                                    output_frame_ctrl,
                                    rx_frame.seq_num,
                                    timeStamp,
                                    payload,
                                    sizeof(payload),
                                    true);
                // 发�?数据
                Protocol_SerializeFrame(send_buf, sizeof(send_buf), &resp);
                SEGGER_RTT_printf(0, "30/17 ACK frame (%u bytes):\r\n",
                                  (unsigned)(12 + sizeof(payload) + 4));
                hex_dump_simple(send_buf, 12 + sizeof(payload) + 4);
                HAL_UART_Transmit(&huart3, send_buf, 12 + sizeof(payload) + 4, 100);
            }
		}
        else if ((mcmd == 0x30) && (scmd == 0x18)) /* 按摩模块设备信息查询 */
        {
            rt_uint8_t output_frame_ctrl = FRAME_CTL_TYPE_ACK;
            uint16_t rx_data_len_18 = (uint16_t)rx_frame.payload[2] | ((uint16_t)rx_frame.payload[3] << 8);  /* data_len 小端�?(2026-03-10) */
            (void)rx_data_len_18;
            uint8_t payload[1 + 1 + 2 + 24] = {0x30, 0x18, 0x18, 0x00, 0x00, 0x06, 0x01};

            get_sw_version(payload + 7);
            rt_memset(payload + 10, 0, sizeof(payload) - 10);

            if (rx_frame.need_ack)
            {
                if (rx_frame.crc_enabled)
                    output_frame_ctrl |= FRAME_CTL_CRC_EN;
                Protocol_BuildFrame(&resp,
                                    output_frame_ctrl,
                                    rx_frame.seq_num,
                                    timeStamp,
                                    payload,
                                    sizeof(payload),
                                    true);
                // 发�?数据
                Protocol_SerializeFrame(send_buf, sizeof(send_buf), &resp);
                HAL_UART_Transmit(&huart3, send_buf, 12 + sizeof(payload) + 4, 100);
            }
        }
        /*------------------------------------------------------------------------*/
        else if ((mcmd == 0xF0) && (scmd == 0x01)) /* 开始OTA请求 */
        {
            unsigned char status = DEVICE_READY;

            OTA_LOG("F0/01 start request: payload_len=%u seq=%u", (unsigned)rx_frame.payload_len,
                    (unsigned)rx_frame.seq_num);

            /* 软件版本（从payload[2]开始）(2026-10-07) */
            rt_memset((unsigned char *)&s_iap, 0, sizeof(s_iap));
            rt_memcpy(s_iap.sw_ver, &rx_frame.payload[2], 3);
            OTA_LOG("target version=%u.%u.%u", s_iap.sw_ver[0], s_iap.sw_ver[1], s_iap.sw_ver[2]);

            /* 固件类型 */
            if (rx_frame.payload[5] != 0x06)
            {
                status = FW_TYPE_ERROR;
            }
            OTA_LOG("firmware type=0x%02X", rx_frame.payload[5]);

            /* 固件文件大小 */
            unsigned int size = rx_frame.payload[6];
            size <<= 8;
            size |= rx_frame.payload[7];
            size <<= 8;
            size |= rx_frame.payload[8];
            size <<= 8;
            size |= rx_frame.payload[9];
            OTA_LOG("firmware size=%u bytes", size);
            if ((size > APP_SIZE) || (size <= 20 * 1024))
            {
                status = FW_SIZE_ERROR;
            }
            else
            {
                s_iap.file_size = size;
            }

            /* 数据包的数量 */
            unsigned pack_num = rx_frame.payload[10];
            pack_num <<= 8;
            pack_num |= rx_frame.payload[11];
            OTA_LOG("controller declared packets=%u", pack_num);
            if (pack_num == 0)
            {
                status = DATA_LEN_ERROR;
            }

            /* 固件文件校验�?*/
            unsigned int crc = rx_frame.payload[12];
            crc <<= 8;
            crc |= rx_frame.payload[13];
            crc <<= 8;
            crc |= rx_frame.payload[14];
            crc <<= 8;
            crc |= rx_frame.payload[15];
            OTA_LOG("file checksum=0x%08X", crc);
            s_iap.file_crc = crc;

            unsigned short pack_size = rx_frame.payload[16];
            pack_size <<= 8;
            pack_size |= rx_frame.payload[17];
            OTA_LOG("controller declared packet size=%u, device fixed packet size=%u",
                    pack_size, OTA_FIXED_PACK_SIZE);
            if (pack_size == 0)
            {
                status = FW_PACK_ERROR;
            }

            /* 设备端固定按128字节请求，控制盒后续必须按设备请求长度返回。 */
            if (status == DEVICE_READY)
            {
                s_iap.pack_size = OTA_FIXED_PACK_SIZE;
                s_iap.total_pack_num = (s_iap.file_size + OTA_FIXED_PACK_SIZE - 1U) /
                                       OTA_FIXED_PACK_SIZE;
                OTA_LOG("using fixed packet size=%u, calculated total packets=%u",
                        (unsigned)s_iap.pack_size, (unsigned)s_iap.total_pack_num);
            }

            OTA_LOG("start validation result=0x%02X", status);
            /* 启动IAP准备工作 */
            unsigned char erase_flag = 0;
            if (status == DEVICE_READY)
            {
                erase_flag = 1;
                s_iap.step = IAP_START_STATUS;
                s_iap.total_time_out = 1000 * 300; /*升级过程监控 */
                s_iap.iap_tick = rt_tick_get_millisecond();
                s_iap.req_tick = rt_tick_get_millisecond() - TRY_TIME_INTER;
                s_iap.pack_num = 1;
                s_iap.try_cnt = IAP_TRY_CNT;
                OTA_LOG("OTA session started: timeout=%ums first_packet=1 retries=%u",
                        s_iap.total_time_out, IAP_TRY_CNT);
            }

            /* 开始OTA回复 - OTA命令必须应答，不受need_ack标志限制 (2026-10-07) */
            unsigned char output_frame_ctrl = FRAME_CTL_TYPE_ACK;
            unsigned char payload[5] = {0xF0, 0x01, 0x01, 0x00};
            payload[4] = status;

            if (rx_frame.crc_enabled)
            {
                output_frame_ctrl |= FRAME_CTL_CRC_EN;
            }

            Protocol_BuildFrame(&resp,
                                output_frame_ctrl,
                                rx_frame.seq_num,
                                timeStamp,
                                payload,
                                sizeof(payload),
                                true);
            // 发�?数据
            Protocol_SerializeFrame(send_buf, sizeof(send_buf), &resp);
            HAL_UART_Transmit(&huart3, send_buf, 12 + sizeof(payload) + 4, 100);
            OTA_LOG("F0/01 response sent: status=0x%02X", status);

            if (erase_flag)
            {
                OTA_LOG("erasing BIN flash area...");
                bin_flash_erase();
                OTA_LOG("BIN flash erase done");
            }
        }
        else if ((mcmd == 0xF0) && (scmd == 0x03)) /* 结束OTA请求 */
        {
            unsigned char cmd = rx_frame.payload[4];
            OTA_LOG("F0/03 finish request: cmd=%u", (unsigned)cmd);
            if (cmd <= 2)
            {
                rt_memset(&s_iap, 0, sizeof(s_iap));
                OTA_LOG("OTA session cleared by finish command");
            }

            /* 结束OTA回复 - OTA命令必须应答，不受need_ack标志限制 (2026-10-07) */
            unsigned char output_frame_ctrl = FRAME_CTL_TYPE_ACK;
            unsigned char payload[5] = {0xF0, 0x03, 0x01, 0x00};

            if (rx_frame.crc_enabled)
            {
                output_frame_ctrl |= FRAME_CTL_CRC_EN;
            }

            Protocol_BuildFrame(&resp,
                                output_frame_ctrl,
                                rx_frame.seq_num,
                                timeStamp,
                                payload,
                                sizeof(payload),
                                true);
            // 发�?数据
            Protocol_SerializeFrame(send_buf, sizeof(send_buf), &resp);
            HAL_UART_Transmit(&huart3, send_buf, 12 + sizeof(payload) + 4, 100);
            OTA_LOG("F0/03 response sent");
        }
        /*------------------------------------------------------------------------*/
        else
        {
            rt_kprintf("[WARN] Unhandled CMD: MCMD=0x%02X SCMD=0x%02X\n", mcmd, scmd);
        }
        comm_state = STATE_BACK_WAIT;
        break;
    }
    case STATE_BACK_WAIT:
    {
        rt_memset(&rx_frame, 0, sizeof(&rx_frame));
        rt_memset(recv_buf, 0, sizeof(recv_buf));
        recv_len = 0;
        comm_state = STATE_WAIT_RECV;
        break;
    }
    default:
        break;
    }

#if 1
    if (s_iap.iap_tick == 0)
    {
        /* 周期性上报 (2026-08-27) */
        if (rt_tick_get_millisecond() - start_tick > Upload_Time)
        {
            upload_StatusPackage();
            start_tick = rt_tick_get_millisecond();
        }

        /* 气囊命令变化时立即发送一帧 (2026-08-27) */
        if (g_posture_changed)
        {
            upload_StatusPackage();
        }

        if (rt_tick_get_millisecond() - count_tick > 1000)
        {
            timeStamp++;
            count_tick = rt_tick_get_millisecond();
        }
    }
#endif

    /* IAP请求监控 */
    if (s_iap.req_tick)
    {
        unsigned int t = rt_tick_get_millisecond() - s_iap.req_tick;
        if (t >= TRY_TIME_INTER)
        {
            s_iap.req_tick = rt_tick_get_millisecond();
            if ((s_iap.step == IAP_START_STATUS) || (s_iap.step == IAP_REC_BIN))
            {
                s_iap.step = IAP_REC_BIN;
                if (s_iap.try_cnt)
                {
                    static unsigned short seq;
                    unsigned char payload[8] = {0xF0, 0x02, 0x00, 0x04};

                    if (s_iap.try_cnt == IAP_TRY_CNT)
                    {
                        seq = seq_num;
                        seq_num++;
                    }
                    s_iap.try_cnt--;
                    OTA_LOG("request packet %u/%u: size=%u retry_left=%u seq=%u",
                            (unsigned)s_iap.pack_num, (unsigned)s_iap.total_pack_num,
                            (unsigned)((s_iap.pack_num == s_iap.total_pack_num) ?
                                       (unsigned short)(s_iap.file_size - (uint32_t)(s_iap.pack_num - 1) * s_iap.pack_size) : s_iap.pack_size),
                            (unsigned)s_iap.try_cnt, (unsigned)seq);
                    rt_uint8_t output_frame_ctrl = FRAME_CTL_TYPE_DATA;
                    payload[4] = s_iap.pack_num >> 8;
                    payload[5] = s_iap.pack_num & 0xFF;
                    if (s_iap.pack_num == s_iap.total_pack_num)
                    {
                        unsigned short temp_len;
                        /* 用uint32_t中间变量防止乘法结果被截断到16位 (2026-07-27) */
                        uint32_t already_sent_2 = (uint32_t)(s_iap.pack_num - 1) * s_iap.pack_size;
                        temp_len = (unsigned short)(s_iap.file_size - already_sent_2);
                        OTA_LOG("last packet request size=%u", (unsigned)temp_len);
                        if ((temp_len == 0) || (temp_len > s_iap.pack_size))
                        {
                            OTA_LOG("last packet size invalid: %u", (unsigned)temp_len);
                            iap_result_report(0);
                            return;
                        }
                        else
                        {
                            payload[6] = temp_len >> 8;
                            payload[7] = temp_len & 0xFF;
                        }
                    }
                    else
                    {
                        payload[6] = s_iap.pack_size >> 8;
                        payload[7] = s_iap.pack_size & 0xFF;
                    }

                    output_frame_ctrl |= FRAME_CTL_CRC_EN;
                    output_frame_ctrl |= FRAME_CTL_ACK_REQ;
                    Protocol_BuildFrame(&resp, output_frame_ctrl, seq, timeStamp, payload, sizeof(payload), true);
                    Protocol_SerializeFrame(send_buf, sizeof(send_buf), &resp);
                    HAL_UART_Transmit(&huart3, send_buf, 12 + sizeof(payload) + 4, 50);
                    OTA_LOG("F0/02 data request sent");
                }
                else
                {
                    /* 重发机会用完 */
                    OTA_LOG("packet %u retries exhausted; aborting OTA", (unsigned)s_iap.pack_num);
                    memset((unsigned char *)&s_iap, 0, sizeof(s_iap));
                }
            }
        }
    }

    /* iap全程监控 */
    unsigned int temp = rt_tick_get_millisecond() - s_iap.iap_tick;
    if ((temp >= 100) && s_iap.iap_tick)
    {
        if (s_iap.total_time_out >= temp)
        {
            s_iap.total_time_out -= temp;
            s_iap.iap_tick = rt_tick_get_millisecond();
        }
        else
        {
            OTA_LOG("OTA session timeout; reporting failure");
            memset((unsigned char *)&s_iap, 0, sizeof(s_iap));
            iap_result_report(5);
        }
    }

    /* 升级成功后第一次上�?*/
    if (first_flag == 0)
    {
        t_flash_data flash_data;

        memset((unsigned char *)&s_iap, 0, sizeof(s_iap));
        first_flag = 1;

        STM_Flash_Read(DATA_ADDR, (unsigned int *)&flash_data, sizeof(flash_data) >> 2);
        if (flash_data.flag == IAP_PRE_OK)
        {
            OTA_LOG("OTA success flag detected after reboot; reporting success");
            flash_data.flag = 0;
            data_flash_write(DATA_ADDR, (unsigned char *)&flash_data, sizeof(flash_data));
            iap_result_report(0);
        }
    }
}

////////////////////////////////////////////////////////////////////////////////////

/* 定义线程栈与控制块（静态分配） */
#define OUTPUT_THREAD_STACK_SIZE 2048
struct rt_event output_uart_rx_event; // 静态事件对�?
static struct rt_thread output_thread;
static rt_uint8_t output_thread_stack[OUTPUT_THREAD_STACK_SIZE];

/*------------------/-------------------/-------------------/------------------/
 * @brief   线程入口
 * @param   none
 * @return  none.
 * @note    none
/-------------------/-------------------/-------------------/-----------------*/
static void output_thread_entry(void *parameter)
{
    (void)parameter; /* 未使用的参数 (2026-02-24) */
    while (1)
    {
        comm_state_machine_run();
        rt_thread_mdelay(10);
    }
}

/*------------------/-------------------/-------------------/------------------/
 * @brief   线程初始�?
 * @param   none
 * @return  none.
 * @note    none
/-------------------/-------------------/-------------------/-----------------*/
int output_thread_init(void)
{
    rt_err_t result1 = rt_event_init(&output_uart_rx_event, "uart_rx_evt", RT_IPC_FLAG_FIFO);
    if (result1 != RT_EOK)
        return -RT_ERROR;
    rt_thread_init(&output_thread,              // 线程控制�?
                   "output_task",               // 名称
                   output_thread_entry,         // 入口函数
                   RT_NULL,                     // 参数
                   &output_thread_stack[0],     // 栈起始地址    
                   sizeof(output_thread_stack), // 栈大�?
                   10,                          // 优先�?�?
                   10);                         // 时间�?
    rt_thread_startup(&output_thread);          // 启动线程
    return RT_EOK;
}
INIT_APP_EXPORT(output_thread_init);
