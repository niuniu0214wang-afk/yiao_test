#!/usr/bin/env python3
"""
BMI信息注入 & 气囊响应捕获工具
模拟上位机向STM32发送用户身高/体重信息（0x30/0x17），
并捕获解析设备返回的气囊配置（0x02/0x10 ACK帧）。

帧格式（protocol_parser.h）：
  [0xA5][0xA5][VER=0x01][FCTL][SEQ 2B LE][TS 4B LE][PLEN 2B LE]
  [PAYLOAD...][CRC16-SUM 2B LE][0x0D][0x0A]

FCTL: bit7=CRC, bit6=需要ACK, bit[5:4]=加密, bit0=ACK帧(1)/DATA帧(0)

用法：在 PyCharm 中直接运行此脚本。
(2026-07-28)
"""

import struct
import threading
import time
import tkinter as tk
from tkinter import ttk, scrolledtext, messagebox

try:
    import serial
    import serial.tools.list_ports
    SERIAL_OK = True
except ImportError:
    SERIAL_OK = False

# ─── 协议常量 ──────────────────────────────────────────────────────────────────
FRAME_HEAD      = bytes([0xA5, 0xA5])
VERSION         = 0x01
FCTL_CRC        = 0x80  # bit7
FCTL_ACK_REQ    = 0x40  # bit6
FCTL_DATA       = 0x00  # bit0=0
FCTL_ACK        = 0x01  # bit0=1

# 气囊字段名称（共9字节，对应 AirbagProfile 结构）
AIRBAG_LABELS = [
    '头部', '肩部', '腰部',
    '臀部1', '臀部2', '臀部3', '臀部4',
    '腰部补位', '小腿',
]

POSTURE_MAP = {0x01: '仰卧', 0x02: '左侧卧', 0x03: '右侧卧', 0xFF: '无效/无人'}

# ─── 协议工具函数 ──────────────────────────────────────────────────────────────

def _crc16(data: bytes) -> int:
    """16位累加校验和，与 Protocol_Checksum16 一致"""
    return sum(data) & 0xFFFF


def build_frame(payload: bytes, need_ack: bool = True,
                seq: int = 0, timestamp: int = 0) -> bytes:
    """构造一帧 DATA 帧（不加密，带CRC）"""
    fctl = FCTL_CRC | (FCTL_ACK_REQ if need_ack else 0) | FCTL_DATA
    header = struct.pack('<BBBBHIH',
                         0xA5, 0xA5, VERSION, fctl,
                         seq & 0xFFFF, timestamp & 0xFFFFFFFF,
                         len(payload))
    crc = _crc16(header + payload)
    return header + payload + struct.pack('<H', crc) + b'\x0D\x0A'


def try_parse_frame(buf: bytearray):
    """
    尝试从字节缓冲区中解析一帧。
    返回 (payload, frame_ctl, consumed_bytes) 成功时
         (None, None, consumed_bytes)              帧头无效时（跳过consumed_bytes）
         (None, None, 0)                           数据不足，等待更多数据
    """
    # 搜索帧头
    idx = -1
    for i in range(len(buf) - 1):
        if buf[i] == 0xA5 and buf[i + 1] == 0xA5:
            idx = i
            break
    if idx < 0:
        return None, None, max(0, len(buf) - 1)  # 没有帧头，丢弃除最后一字节外的所有

    if len(buf) - idx < 12:
        return None, None, idx  # 丢弃idx之前的垃圾，等待更多数据

    fctl        = buf[idx + 3]
    payload_len = struct.unpack_from('<H', buf, idx + 10)[0]
    crc_enabled = bool(fctl & 0x80)
    total_len   = 12 + payload_len + 2 + (2 if crc_enabled else 0)  # header+payload+tail+crc

    if payload_len > 2048 or total_len > 2100:
        return None, None, idx + 1  # 长度异常，跳过这个帧头

    if len(buf) - idx < total_len:
        return None, None, idx  # 数据不足

    raw = bytes(buf[idx: idx + total_len])
    payload = raw[12: 12 + payload_len]

    if crc_enabled:
        crc_recv = struct.unpack_from('<H', raw, 12 + payload_len)[0]
        crc_calc = _crc16(raw[:12 + payload_len])
        if crc_recv != crc_calc:
            return None, None, idx + 1  # CRC 不匹配，跳过

    return payload, fctl, idx + total_len


def make_0x30_0x17(gender_l: int, height_l: int, weight_l: int, softness_l: int,
                   gender_r: int, height_r: int, weight_r: int, softness_r: int,
                   seq: int = 0) -> bytes:
    """构造用户BMI下发帧（MCMD=0x30, SCMD=0x17）"""
    # payload[2..3] = data_len（设备编号2B + 左右用户各4B = 10字节），小端
    payload = bytes([0x30, 0x17, 0x0A, 0x00,
                     0x00, 0x00,          # 设备编号 [4][5]
                     gender_l & 0xFF,
                     height_l & 0xFF,
                     weight_l & 0xFF,
                     softness_l & 0xFF,
                     gender_r & 0xFF,
                     height_r & 0xFF,
                     weight_r & 0xFF,
                     softness_r & 0xFF])
    return build_frame(payload, need_ack=True, seq=seq)


def make_0x02_0x10(seq: int = 0) -> bytes:
    """构造状态查询帧（MCMD=0x02, SCMD=0x10）"""
    # cmd=0x01 查询状态上报
    payload = bytes([0x02, 0x10, 0x02, 0x00, 0x00, 0x01])
    return build_frame(payload, need_ack=True, seq=seq)


def parse_0x02_0x10_payload(payload: bytes) -> dict | None:
    """解析 0x02/0x10 响应 payload（至少42字节）"""
    if len(payload) < 42:
        return None
    if payload[0] != 0x02 or payload[1] != 0x10:
        return None

    def pos_name(v):
        return POSTURE_MAP.get(v, f'0x{v:02X}')

    # 根据 myOutput_deal.c STATE_HANDLE_CMD 0x02/0x10 分支：
    #   payload[4]  = g_posture_0  （右床睡姿）
    #   payload[14] = g_posture_1  （左床睡姿）
    #   payload[24..32] = 左床气囊（9字节）
    #   payload[33..41] = 右床气囊（9字节）
    return {
        'posture_right': pos_name(payload[4]),
        'posture_left':  pos_name(payload[14]),
        'airbag_left':   list(payload[24:33]),
        'airbag_right':  list(payload[33:42]),
    }


# ─── 串口管理器 ────────────────────────────────────────────────────────────────

class SerialManager:
    def __init__(self, on_frame, on_log):
        self._ser    = None
        self._thread = None
        self._stop   = threading.Event()
        self._buf    = bytearray()
        self._seq    = 0
        self.on_frame = on_frame  # callback(payload, fctl)
        self.on_log   = on_log    # callback(text)

    def connect(self, port: str, baud: int) -> bool:
        if not SERIAL_OK:
            self.on_log('[错误] pyserial 未安装，请 pip install pyserial\n')
            return False
        try:
            self._ser = serial.Serial(port, baud, timeout=0.1)
            self._stop.clear()
            self._thread = threading.Thread(target=self._recv_loop, daemon=True)
            self._thread.start()
            self.on_log(f'[连接] {port} @ {baud} bps\n')
            return True
        except Exception as e:
            self.on_log(f'[错误] 打开串口失败: {e}\n')
            return False

    def disconnect(self):
        self._stop.set()
        if self._ser and self._ser.is_open:
            self._ser.close()
        self._ser = None
        self._buf.clear()
        self.on_log('[断开] 串口已关闭\n')

    def send(self, data: bytes):
        if not self._ser or not self._ser.is_open:
            self.on_log('[错误] 串口未连接\n')
            return
        self._ser.write(data)
        self.on_log(f'[发送 {len(data)}B] ' + ' '.join(f'{b:02X}' for b in data) + '\n')

    def next_seq(self) -> int:
        s = self._seq
        self._seq = (self._seq + 1) & 0xFFFF
        return s

    def _recv_loop(self):
        while not self._stop.is_set():
            try:
                if self._ser and self._ser.in_waiting:
                    chunk = self._ser.read(self._ser.in_waiting)
                    self._buf.extend(chunk)
                    self._process_buf()
                else:
                    time.sleep(0.02)
            except Exception as e:
                self.on_log(f'[接收错误] {e}\n')
                break

    def _process_buf(self):
        while len(self._buf) >= 2:
            payload, fctl, consumed = try_parse_frame(self._buf)
            if consumed > 0:
                del self._buf[:consumed]
            if payload is not None:
                self.on_frame(payload, fctl)
            elif consumed == 0:
                break  # 数据不足，等待


# ─── 主界面 ───────────────────────────────────────────────────────────────────

class App(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title('BMI信息注入 & 气囊响应捕获工具')
        self.resizable(True, True)
        self._mgr = SerialManager(on_frame=self._on_frame, on_log=self._log)
        self._connected = False
        self._build_ui()
        self.protocol('WM_DELETE_WINDOW', self._on_close)

    # ── UI 构建 ────────────────────────────────────────────────────────────────

    def _build_ui(self):
        PAD = dict(padx=6, pady=4)

        # ── 串口设置区 ─────────────────────────────────────────────────────────
        frm_ser = ttk.LabelFrame(self, text='串口设置')
        frm_ser.pack(fill='x', **PAD)

        ttk.Label(frm_ser, text='端口:').grid(row=0, column=0, sticky='e', **PAD)
        self._var_port = tk.StringVar()
        self._cb_port  = ttk.Combobox(frm_ser, textvariable=self._var_port, width=10)
        self._cb_port.grid(row=0, column=1, **PAD)

        ttk.Button(frm_ser, text='刷新', command=self._refresh_ports).grid(row=0, column=2, **PAD)

        ttk.Label(frm_ser, text='波特率:').grid(row=0, column=3, sticky='e', **PAD)
        self._var_baud = tk.StringVar(value='115200')
        ttk.Combobox(frm_ser, textvariable=self._var_baud,
                     values=['9600','19200','38400','57600','115200','230400','460800'],
                     width=9).grid(row=0, column=4, **PAD)

        self._btn_conn = ttk.Button(frm_ser, text='连接', command=self._toggle_conn)
        self._btn_conn.grid(row=0, column=5, padx=10, pady=4)

        self._lbl_status = ttk.Label(frm_ser, text='● 未连接', foreground='gray')
        self._lbl_status.grid(row=0, column=6, **PAD)

        # ── 用户信息输入区 ─────────────────────────────────────────────────────
        frm_bmi = ttk.Frame(self)
        frm_bmi.pack(fill='x', **PAD)

        self._vars = {}  # key -> tk.StringVar

        for col, side in enumerate(['左床 (Left)', '右床 (Right)']):
            sfx = 'l' if col == 0 else 'r'
            frm = ttk.LabelFrame(frm_bmi, text=side)
            frm.grid(row=0, column=col, sticky='nsew', padx=6, pady=4)
            frm_bmi.columnconfigure(col, weight=1)

            for row, (label, key, lo, hi, default) in enumerate([
                ('性别', f'gender_{sfx}', 0, 255, 0),
                ('身高 (cm)', f'height_{sfx}', 100, 250, 170),
                ('体重 (kg)', f'weight_{sfx}', 30,  200, 65),
                ('软硬度 0~100', f'softness_{sfx}', 0, 100, 50),
            ]):
                ttk.Label(frm, text=label).grid(row=row, column=0, sticky='e', **PAD)
                v = tk.StringVar(value=str(default))
                self._vars[key] = (v, lo, hi)
                sb = ttk.Spinbox(frm, from_=lo, to=hi, textvariable=v, width=7)
                sb.grid(row=row, column=1, sticky='w', **PAD)

        # ── 操作按钮区 ─────────────────────────────────────────────────────────
        frm_btn = ttk.Frame(self)
        frm_btn.pack(fill='x', **PAD)

        ttk.Button(frm_btn, text='发送用户信息  0x30/0x17',
                   command=self._send_bmi).pack(side='left', padx=6)
        ttk.Button(frm_btn, text='查询状态  0x02/0x10',
                   command=self._query_status).pack(side='left', padx=6)
        ttk.Button(frm_btn, text='清空日志',
                   command=self._clear_log).pack(side='right', padx=6)

        # ── 气囊结果显示区 ─────────────────────────────────────────────────────
        frm_res = ttk.LabelFrame(self, text='气囊配置响应（0x02/0x10 ACK）')
        frm_res.pack(fill='x', **PAD)

        self._airbag_cells = {}  # (side, idx) -> ttk.Label
        for col, side in enumerate(['left', 'right']):
            label = '左床 Left' if side == 'left' else '右床 Right'
            ttk.Label(frm_res, text=label, font=('', 9, 'bold')).grid(
                row=0, column=col * 2, columnspan=2, sticky='w', padx=6)
            ttk.Label(frm_res, text='睡姿:').grid(row=1, column=col * 2, sticky='e', padx=4)
            lbl_pos = ttk.Label(frm_res, text='—', width=10, anchor='w')
            lbl_pos.grid(row=1, column=col * 2 + 1, sticky='w')
            self._airbag_cells[(side, 'posture')] = lbl_pos

            for i, name in enumerate(AIRBAG_LABELS):
                row = i + 2
                ttk.Label(frm_res, text=f'{name}:').grid(
                    row=row, column=col * 2, sticky='e', padx=4, pady=1)
                lbl = ttk.Label(frm_res, text='—', width=6, relief='sunken', anchor='center')
                lbl.grid(row=row, column=col * 2 + 1, sticky='w', pady=1)
                self._airbag_cells[(side, i)] = lbl

        frm_res.columnconfigure(0, weight=1)
        frm_res.columnconfigure(1, weight=1)
        frm_res.columnconfigure(2, weight=1)
        frm_res.columnconfigure(3, weight=1)

        # ── 日志区 ─────────────────────────────────────────────────────────────
        frm_log = ttk.LabelFrame(self, text='通信日志')
        frm_log.pack(fill='both', expand=True, **PAD)

        self._txt_log = scrolledtext.ScrolledText(frm_log, height=10, wrap='word',
                                                   font=('Consolas', 8))
        self._txt_log.pack(fill='both', expand=True, padx=4, pady=4)
        self._txt_log.config(state='disabled')

        self._refresh_ports()

    # ── 事件处理 ───────────────────────────────────────────────────────────────

    def _refresh_ports(self):
        if SERIAL_OK:
            ports = [p.device for p in serial.tools.list_ports.comports()]
        else:
            ports = []
        self._cb_port['values'] = ports
        if ports:
            self._var_port.set(ports[0])

    def _toggle_conn(self):
        if self._connected:
            self._mgr.disconnect()
            self._connected = False
            self._btn_conn.config(text='连接')
            self._lbl_status.config(text='● 未连接', foreground='gray')
        else:
            port = self._var_port.get().strip()
            baud = int(self._var_baud.get())
            if not port:
                messagebox.showwarning('提示', '请先选择串口端口')
                return
            if self._mgr.connect(port, baud):
                self._connected = True
                self._btn_conn.config(text='断开')
                self._lbl_status.config(text='● 已连接', foreground='green')

    def _read_var(self, key) -> int:
        v, lo, hi = self._vars[key]
        try:
            val = int(v.get())
        except ValueError:
            val = lo
        return max(lo, min(hi, val))

    def _send_bmi(self):
        gl = self._read_var('gender_l')
        hl = self._read_var('height_l');  wl = self._read_var('weight_l')
        sl = self._read_var('softness_l')
        gr = self._read_var('gender_r')
        hr = self._read_var('height_r');  wr = self._read_var('weight_r')
        sr = self._read_var('softness_r')
        frame = make_0x30_0x17(gl, hl, wl, sl, gr, hr, wr, sr,
                               seq=self._mgr.next_seq())
        self._log(f'\n[发送 BMI] 左床: G={gl} H={hl}cm W={wl}kg S={sl}  |  '
                  f'右床: G={gr} H={hr}cm W={wr}kg S={sr}\n')
        self._mgr.send(frame)

    def _query_status(self):
        frame = make_0x02_0x10(seq=self._mgr.next_seq())
        self._log('\n[查询] 发送 0x02/0x10 状态查询\n')
        self._mgr.send(frame)

    def _on_frame(self, payload: bytes, fctl: int):
        """接收线程回调，需切换到主线程更新UI"""
        self.after(0, self._handle_frame, payload, fctl)

    def _handle_frame(self, payload: bytes, fctl: int):
        is_ack = bool(fctl & 0x01)
        hex_str = ' '.join(f'{b:02X}' for b in payload)
        self._log(f'[接收 {"ACK" if is_ack else "CMD"} {len(payload)}B] {hex_str}\n')

        if len(payload) >= 2 and payload[0] == 0x30 and payload[1] == 0x17:
            status = payload[4] if len(payload) > 4 else 0
            self._log(f'  → BMI设置 ACK，status=0x{status:02X} {"OK" if status == 0 else "FAIL"}\n')
            return

        if len(payload) >= 2 and payload[0] == 0x02 and payload[1] == 0x10:
            result = parse_0x02_0x10_payload(payload)
            if result:
                self._update_airbag_display(result)
            else:
                self._log('  → 0x02/0x10 payload 长度不足，无法解析气囊数据\n')

    def _update_airbag_display(self, result: dict):
        self._log(f'  → 睡姿: 左床={result["posture_left"]}  右床={result["posture_right"]}\n')
        for side in ('left', 'right'):
            self._airbag_cells[(side, 'posture')].config(
                text=result[f'posture_{side}'])
            vals = result[f'airbag_{side}']
            self._log(f'  → {side} 气囊: ' + ' '.join(f'{v:3d}' for v in vals) + '\n')
            for i, v in enumerate(vals):
                lbl = self._airbag_cells.get((side, i))
                if lbl:
                    # 用颜色深浅指示压力大小（0=浅蓝，>0 越深）
                    color = '#e8f0fe' if v == 0 else '#4285f4' if v >= 80 else '#7baaf7'
                    lbl.config(text=str(v), background=color)

    def _log(self, text: str):
        def _do():
            self._txt_log.config(state='normal')
            self._txt_log.insert('end', text)
            self._txt_log.see('end')
            self._txt_log.config(state='disabled')
        if threading.current_thread() is threading.main_thread():
            _do()
        else:
            self.after(0, _do)

    def _clear_log(self):
        self._txt_log.config(state='normal')
        self._txt_log.delete('1.0', 'end')
        self._txt_log.config(state='disabled')

    def _on_close(self):
        self._mgr.disconnect()
        self.destroy()


# ─── 入口 ──────────────────────────────────────────────────────────────────────

if __name__ == '__main__':
    if not SERIAL_OK:
        print('[警告] pyserial 未安装，串口功能不可用。请在终端运行：pip install pyserial')
    app = App()
    app.mainloop()
