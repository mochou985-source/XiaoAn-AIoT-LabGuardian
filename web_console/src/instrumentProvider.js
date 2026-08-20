const TWO_PI = Math.PI * 2;

const clamp = (value, min, max) => Math.min(max, Math.max(min, value));

function seededNoise(index, amplitude = 0.025) {
  const raw = Math.sin(index * 12.9898) * 43758.5453;
  return ((raw - Math.floor(raw)) - 0.5) * amplitude;
}

export class MockInstrumentProvider {
  constructor() {
    this.kind = 'mock';
    this.sequence = 18;
  }

  getInstrumentInfo() {
    return {
      kind: 'mock',
      name: '模拟示波器数据源',
      transport: 'LOCAL MOCK',
      connected: true,
      sampleRate: '100 kSa/s',
      channels: ['CH1 输入', 'CH2 输出'],
      gateway: 'SCPI 网关未配置',
    };
  }

  getSnapshot(frequency = 1000) {
    const resistance = 1000;
    const capacitance = 100e-9;
    const theoreticalCutoff = 1 / (TWO_PI * resistance * capacitance);
    const measuredCutoff = 1620;
    const ratio = frequency / measuredCutoff;
    const gainLinear = 1 / Math.sqrt(1 + ratio * ratio);
    const phase = -(Math.atan(ratio) * 180) / Math.PI;

    const waveform = Array.from({ length: 201 }, (_, index) => {
      const timeMs = (index / 200) * 4;
      const radians = TWO_PI * frequency * (timeMs / 1000);
      return {
        time: Number(timeMs.toFixed(3)),
        input: 1.02 * Math.sin(radians) + seededNoise(index),
        output: gainLinear * Math.sin(radians + (phase * Math.PI) / 180) + seededNoise(index + 91, 0.018),
      };
    });

    const response = Array.from({ length: 84 }, (_, index) => {
      const logFrequency = Math.log10(80) + (index / 83) * (Math.log10(20000) - Math.log10(80));
      const hz = 10 ** logFrequency;
      const measuredRatio = hz / measuredCutoff;
      const theoreticalRatio = hz / theoreticalCutoff;
      const measuredGain = 20 * Math.log10(1 / Math.sqrt(1 + measuredRatio * measuredRatio));
      const theoreticalGain = 20 * Math.log10(1 / Math.sqrt(1 + theoreticalRatio * theoreticalRatio));
      return {
        frequency: Math.round(hz),
        measured: measuredGain + seededNoise(index + 33, 0.15),
        theoretical: theoreticalGain,
      };
    });

    return {
      id: `M-${String(++this.sequence).padStart(3, '0')}`,
      capturedAt: new Date(),
      frequency,
      waveform,
      response,
      metrics: {
        resistance,
        capacitance,
        theoreticalCutoff,
        measuredCutoff,
        cutoffError: ((measuredCutoff - theoreticalCutoff) / theoreticalCutoff) * 100,
        gainDb: 20 * Math.log10(gainLinear),
        phase,
        inputVpp: 2.04,
        outputVpp: 2.04 * gainLinear,
      },
    };
  }

  async startAcquisition({ frequency = 1000, durationMs = 1800, onProgress } = {}) {
    const frames = 18;
    for (let frame = 1; frame <= frames; frame += 1) {
      await new Promise((resolve) => setTimeout(resolve, durationMs / frames));
      onProgress?.(clamp(Math.round((frame / frames) * 100), 0, 100));
    }
    return this.getSnapshot(frequency);
  }
}

export class ScpiInstrumentProvider {
  constructor({ gatewayUrl }) {
    this.kind = 'scpi';
    this.gatewayUrl = gatewayUrl;
  }

  async getInstrumentInfo() {
    const response = await fetch(`${this.gatewayUrl}/api/instrument/info`);
    if (!response.ok) throw new Error('示波器网关未响应');
    return response.json();
  }

  async startAcquisition(payload) {
    const response = await fetch(`${this.gatewayUrl}/api/instrument/acquire`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload),
    });
    if (!response.ok) throw new Error('示波器采样失败');
    return response.json();
  }
}

export const instrumentProvider = new MockInstrumentProvider();
