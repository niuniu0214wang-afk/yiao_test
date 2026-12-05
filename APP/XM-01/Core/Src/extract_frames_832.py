from pathlib import Path
import re
from statistics import median

MARKER = bytes.fromhex('AA 55 03 99')
FRAME_LEN = 848
SUM_LEN = 832
DEFAULT_INPUT = Path.home() / 'Desktop' / '宜奥肩部.txt'
DEFAULT_OUTPUT = Path.home() / 'Desktop' / '宜奥肩部_frames_832.txt'


def read_hex_bytes(path: Path) -> bytes:
    text = path.read_text(encoding='utf-8', errors='ignore')
    tokens = re.findall(r'(?i)\b[0-9a-f]{2}\b', text)
    return bytes(int(t, 16) for t in tokens)


def find_frames(data: bytes):
    frames = []
    start = 0
    while True:
        idx = data.find(MARKER, start)
        if idx < 0:
            break
        frame_start = idx + len(MARKER)
        frame_end = frame_start + FRAME_LEN
        if frame_end <= len(data):
            frame = data[frame_start:frame_end]
            frames.append((idx, frame))
        start = idx + 1
    return frames


def fmt_hex_block(data: bytes, width: int = 16) -> str:
    lines = []
    for i in range(0, len(data), width):
        chunk = data[i:i + width]
        lines.append(' '.join(f'{b:02X}' for b in chunk))
    return '\n'.join(lines)


def main():
    import argparse

    parser = argparse.ArgumentParser(description='Extract 848-byte frames after AA 55 03 99 and analyze first 832 bytes.')
    parser.add_argument('-i', '--input', type=Path, default=DEFAULT_INPUT, help='Input hex text file')
    parser.add_argument('-o', '--output', type=Path, default=DEFAULT_OUTPUT, help='Output report txt file')
    args = parser.parse_args()

    data = read_hex_bytes(args.input)
    frames = find_frames(data)

    report = []
    report.append(f'input={args.input}')
    report.append(f'total_hex_bytes={len(data)}')
    report.append(f'frame_count={len(frames)}')
    report.append(f'frame_len_after_marker={FRAME_LEN}')
    report.append(f'sum_len={SUM_LEN}')
    report.append('')

    sums = []
    for n, (marker_pos, frame) in enumerate(frames, 1):
        payload = frame[:SUM_LEN]
        frame_sum = sum(payload)
        sums.append(frame_sum)
        report.append(f'frame {n}')
        report.append(f'  marker_pos={marker_pos}')
        report.append(f'  payload_len={len(payload)}')
        report.append(f'  frame_sum_dec={frame_sum}')
        report.append(f'  frame_sum_hex=0x{frame_sum:04X}')
        report.append('  payload_hex:')
        report.append(fmt_hex_block(payload))
        report.append('')

    if sums:
        report.append('summary')
        report.append(f'  min_sum={min(sums)}')
        report.append(f'  max_sum={max(sums)}')
        report.append(f'  median_sum={median(sums)}')

    args.output.write_text('\n'.join(report), encoding='utf-8')
    print(f'Wrote {args.output}')
    print(f'Frames: {len(frames)}')
    if sums:
        print(f'First frame sum: {sums[0]} (0x{sums[0]:04X})')
        print(f'Min sum: {min(sums)}')
        print(f'Max sum: {max(sums)}')
        print(f'Median sum: {median(sums)}')


if __name__ == '__main__':
    main()
