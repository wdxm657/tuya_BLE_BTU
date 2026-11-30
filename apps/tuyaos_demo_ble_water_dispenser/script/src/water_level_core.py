"""Serial parsing and three-channel continuous water-level algorithm."""

from __future__ import annotations

from collections import deque
from dataclasses import dataclass
from datetime import datetime
from math import isfinite
from statistics import fmean, median
import re
from typing import Deque, Iterable, Optional, Sequence


ALGORITHM_CHANNEL_COUNT = 3
CHANNEL_COUNT = ALGORITHM_CHANNEL_COUNT
CREF_PF = 20.0


@dataclass(frozen=True)
class SensorFrame:
    timestamp: datetime
    temperature_c: Optional[float]
    data_ref: Optional[int]
    freq_ref_mhz: Optional[float]
    data_ch: tuple[Optional[int], ...]
    freq_ch_mhz: tuple[Optional[float], ...]
    cap_pf: tuple[float, ...]
    source: str


@dataclass(frozen=True)
class AlgorithmResult:
    timestamp: datetime
    raw_cap: tuple[float, ...]
    empty_baseline: Optional[tuple[float, ...]]
    full_calibration: Optional[tuple[float, ...]]
    raw_delta: Optional[tuple[float, ...]]
    full_span: Optional[tuple[float, ...]]
    delta_sum: Optional[float]
    full_sum: Optional[float]
    normalized_level_percent: Optional[float]
    median_level_percent: Optional[float]
    raw_level_percent: Optional[float]  # Filtered, before the display clamp.
    level_percent: Optional[float]


class MCP1081Parser:
    """Parse both verbose MCP1081 logs and compact S,... frames."""

    _temp_re = re.compile(r"\bT:\s*([-+]?\d+(?:\.\d+)?)")
    _ref_re = re.compile(
        r"data_ref:\s*(\d+)(?:\s+freq_ref:\s*([-+]?\d+(?:\.\d+)?)\s*MHz)?"
    )
    _ch_re = re.compile(
        r"data_ch\[(\d+)\]:\s*(\d+)"
        r"(?:\s+freq_ch\[\d+\]:\s*([-+]?\d+(?:\.\d+)?)\s*MHz)?"
        r"(?:\s+cap_ch\[\d+\]:\s*([-+]?\d+(?:\.\d+)?)\s*pF)?"
    )

    def __init__(self) -> None:
        self.reset()

    def reset(self) -> None:
        self._temperature: Optional[float] = None
        self._data_ref: Optional[int] = None
        self._freq_ref: Optional[float] = None
        self._reset_channels()

    def _reset_channels(self) -> None:
        self._data_ch: list[Optional[int]] = [None] * CHANNEL_COUNT
        self._freq_ch: list[Optional[float]] = [None] * CHANNEL_COUNT
        self._cap_ch: list[Optional[float]] = [None] * CHANNEL_COUNT

    def feed_line(self, line: str) -> Optional[SensorFrame]:
        text = line.strip()
        if not text:
            return None
        if text.startswith("S,"):
            self.reset()
            return self._parse_compact(text)

        match = self._temp_re.search(text)
        if match:
            # A temperature line starts a new verbose measurement block.
            self.reset()
            self._temperature = float(match.group(1))
            return None

        match = self._ref_re.search(text)
        if match:
            self._reset_channels()
            self._data_ref = int(match.group(1))
            self._freq_ref = float(match.group(2)) if match.group(2) else None
            return None

        match = self._ch_re.search(text)
        if not match:
            return None
        channel = int(match.group(1))
        if not 0 <= channel < CHANNEL_COUNT:
            return None
        if channel == 0:
            self._reset_channels()
        self._data_ch[channel] = int(match.group(2))
        self._freq_ch[channel] = float(match.group(3)) if match.group(3) else None
        if match.group(4):
            self._cap_ch[channel] = float(match.group(4))
        elif self._data_ref:
            self._cap_ch[channel] = self._data_ch[channel] / self._data_ref * CREF_PF

        if all(value is not None for value in self._cap_ch):
            frame = self._build_frame("verbose")
            self.reset()
            return frame
        return None

    def _parse_compact(self, text: str) -> Optional[SensorFrame]:
        fields = [field.strip() for field in text.split(",")]
        # S,ref,ch0,...,temp, with three channels or ten in older firmware.
        if len(fields) not in (CHANNEL_COUNT + 3, 13):
            return None
        try:
            data_ref = int(fields[1])
            channel_data = [int(value) for value in fields[2:2 + CHANNEL_COUNT]]
            temperature = float(fields[-1])
        except (ValueError, IndexError):
            return None
        if data_ref <= 0:
            return None
        caps = [value / data_ref * CREF_PF for value in channel_data]
        return SensorFrame(
            timestamp=datetime.now(),
            temperature_c=temperature,
            data_ref=data_ref,
            freq_ref_mhz=None,
            data_ch=tuple(channel_data),
            freq_ch_mhz=(None,) * CHANNEL_COUNT,
            cap_pf=tuple(caps),
            source="compact",
        )

    def _build_frame(self, source: str) -> SensorFrame:
        return SensorFrame(
            timestamp=datetime.now(),
            temperature_c=self._temperature,
            data_ref=self._data_ref,
            freq_ref_mhz=self._freq_ref,
            data_ch=tuple(self._data_ch),
            freq_ch_mhz=tuple(self._freq_ch),
            cap_pf=tuple(float(value) for value in self._cap_ch),  # type: ignore[arg-type]
            source=source,
        )


class WaterLevelAlgorithm:
    """Normalize the sum of three signed deltas, then filter the percentage."""

    def __init__(self, median_window: int = 5, average_window: int = 10) -> None:
        self.empty_baseline: Optional[tuple[float, ...]] = None
        self.full_calibration: Optional[tuple[float, ...]] = None
        self.median_window = max(1, int(median_window))
        self.average_window = max(1, int(average_window))
        self._median_buffer: Deque[float]
        self._average_buffer: Deque[float]
        self.reset_filters()

    @property
    def calibrated(self) -> bool:
        return self.empty_baseline is not None and self.full_calibration is not None

    def configure_windows(self, median_window: int, average_window: int) -> None:
        median_window = max(1, int(median_window))
        average_window = max(1, int(average_window))
        if (median_window, average_window) != (self.median_window, self.average_window):
            self.median_window = median_window
            self.average_window = average_window
            self.reset_filters()

    def set_empty(self, caps: Sequence[float]) -> None:
        self.empty_baseline = self._validate_caps(caps)
        self.full_calibration = None
        self.reset_filters()

    def set_full(self, caps: Sequence[float]) -> None:
        full = self._validate_caps(caps)
        if self.empty_baseline is None:
            raise ValueError("请先采集空杯标定。")
        self.validate_full_range(self.empty_baseline, full)
        self.full_calibration = full
        self.reset_filters()

    @staticmethod
    def validate_full_range(empty: Sequence[float], full: Sequence[float]) -> None:
        full_sum = sum(filled - baseline for filled, baseline in zip(full, empty))
        if not isfinite(full_sum) or abs(full_sum) <= 1e-12:
            raise ValueError("满杯与空杯的三通道电容差之和为零或过小，无法计算水位。")

    def clear_calibration(self) -> None:
        self.empty_baseline = None
        self.full_calibration = None
        self.reset_filters()

    def reset_filters(self) -> None:
        self._median_buffer = deque(maxlen=self.median_window)
        self._average_buffer = deque(maxlen=self.average_window)

    def process(self, caps: Sequence[float], timestamp: Optional[datetime] = None) -> AlgorithmResult:
        raw_cap = self._validate_caps(caps)
        empty, full = self.empty_baseline, self.full_calibration
        raw_delta = None
        full_span = None
        delta_sum = full_sum = None
        normalized_level = median_level = raw_level = level = None
        if empty is not None:
            raw_delta = tuple(cap - baseline for cap, baseline in zip(raw_cap, empty))
            delta_sum = sum(raw_delta)
            if full is not None:
                full_span = tuple(cap - baseline for cap, baseline in zip(full, empty))
                full_sum = sum(full_span)
                normalized_level = delta_sum / full_sum * 100.0
                self._median_buffer.append(normalized_level)
                median_level = float(median(self._median_buffer))
                self._average_buffer.append(median_level)
                raw_level = fmean(self._average_buffer)
                level = min(100.0, max(0.0, raw_level))
        return AlgorithmResult(
            timestamp=timestamp or datetime.now(), raw_cap=raw_cap, empty_baseline=empty,
            full_calibration=full, raw_delta=raw_delta, full_span=full_span,
            delta_sum=delta_sum, full_sum=full_sum, normalized_level_percent=normalized_level,
            median_level_percent=median_level, raw_level_percent=raw_level, level_percent=level,
        )

    @staticmethod
    def average_frames(frames: Iterable[SensorFrame]) -> tuple[float, ...]:
        items = list(frames)
        if not items:
            raise ValueError("没有可用于标定的有效数据帧")
        return tuple(fmean(frame.cap_pf[i] for frame in items) for i in range(ALGORITHM_CHANNEL_COUNT))

    @staticmethod
    def _validate_caps(caps: Sequence[float]) -> tuple[float, ...]:
        if len(caps) != ALGORITHM_CHANNEL_COUNT:
            raise ValueError(f"必须提供 {CHANNEL_COUNT} 个通道的电容值")
        return tuple(float(value) for value in caps)
