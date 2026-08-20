import elecRaw from '../../sdcard_pack/LG/KB/ELEC.JL?raw';
import physRaw from '../../sdcard_pack/LG/KB/PHYS.JL?raw';
import chemRaw from '../../sdcard_pack/LG/KB/CHEM.JL?raw';
import middleSchoolRaw from '../../sdcard_pack/LG/KB/MIDDLE_SCHOOL.JL?raw';
import embedRaw from '../../sdcard_pack/LG/KB/EMBED.JL?raw';

// The legacy sample set is kept only as a source for the unpublished MCU draft card.
// Published cards below are parsed from the same JSONL files that ship on the P4 SD card.
const legacyKnowledgeCards = [
  {
    id: 'kb-scope-fg', domain: '电子', title: '函数发生器与示波器',
    aliases: ['函数发生器', '示波器', '触发电平', '探头倍率'],
    summary: '低压教学电路中的信号源、示波器设置、公共地检查与常见波形排障。',
    detail: '输出关闭时先确认公共参考地，再接线后开启输出。示波器先使用十倍探头和直流耦合；幅值约翻倍时优先核对信号源五十欧与高阻负载设置。',
    origin: 'SD 卡 /LG/KB/ELEC.JL', version: '2026.08', offline: true,
    sources: ['Tektronix 探头基础资料', 'Keysight 信号源负载说明'],
  },
  {
    id: 'kb-filter', domain: '电子', title: '滤波器特性',
    aliases: ['低通', '高通', '截止频率', '波特图', '三分贝'],
    summary: 'RC 滤波器的理论计算、扫频测量、截止点验证与误差来源。',
    detail: '保持输入幅值一致，先测十分之一倍、截止点和十倍频率，再在三分贝附近细扫。偏差应同时检查器件容差、信号源内阻、后级加载和探头倍率。',
    origin: 'P4 内置卡片 + SD 扩展', version: '2026.08', offline: true,
    sources: ['实验指导书', '仪器数据手册'],
  },
  {
    id: 'kb-wavegen', domain: '电子', title: '波形发生电路',
    aliases: ['方波发生器', '文氏桥', '五五五定时器', '不起振'],
    summary: '方波和正弦波发生电路的方案选择、参数确认与分级排障。',
    detail: '先确认目标波形、频率、供电和负载。方波入门可选多谐振器，正弦波可选运放文氏桥；不起振先查供电、反馈极性、增益和阻容接法。',
    origin: 'SD 卡 /LG/KB/ELEC.JL', version: '2026.08', offline: true,
    sources: ['TI 运放应用资料'],
  },
  {
    id: 'kb-transient', domain: '电子', title: '暂态与谐振',
    aliases: ['RC 暂态', '时间常数', 'RLC', '谐振', '相位差'],
    summary: '一阶暂态、时间常数与 RLC 谐振的测量步骤和安全边界。',
    detail: '阻容暂态可用方波观察充放电，并记录理论时间常数与实测值。谐振实验必须先小信号和限流，偏差常来自元件容差、信号源内阻和探头负载。',
    origin: 'P4 内置卡片', version: '2026.08', offline: true,
    sources: ['基础电路实验指导书'],
  },
  {
    id: 'kb-sensor', domain: '电子', title: '传感器与校准',
    aliases: ['温湿度', '气体传感器', '校准', '预热', '基线'],
    summary: '传感器预热、原始值验证、稳定基线和受控阶跃响应。',
    detail: '先核对型号、接口、预热时间和原始值。稳定环境采集一段时间形成基线，再做受控响应；恒定默认值可能是占位，响应慢可能来自滤波、封装惯性或安装位置。',
    origin: 'SD 卡 /LG/KB/ELEC.JL', version: '2026.08', offline: true,
    sources: ['传感器数据手册'],
  },
  {
    id: 'kb-mcu', domain: '嵌入式', title: '开发板上手与串口调试',
    aliases: ['ESP32', 'STM32', 'MSPM0', '串口日志', '烧录失败'],
    summary: '开发板供电、枚举、串口日志、最小程序和分层排障。',
    detail: '先确认板卡型号、供电与下载接口，再验证串口枚举和最小程序。遇到异常先保留完整启动日志，区分编译、下载、启动和外设阶段，避免同时修改多个变量。',
    origin: 'Web 扩展卡片', version: '2026.08', offline: true,
    sources: ['乐鑫中文文档', 'ST/TI 官方资料'],
  },
  {
    id: 'kb-uncertainty', domain: '物理', title: '测量与不确定度',
    aliases: ['误差', '不确定度', '有效数字', '线性拟合'],
    summary: '重复测量、异常值、有效数字、不确定度与拟合结果表达。',
    detail: '原始数据不要过早修约。先区分随机波动与固定偏差，再报告平均值、不确定度和单位；拟合时同时检查散点与残差。',
    origin: 'SD 卡 /LG/KB/PHYS.JL', version: '2026.08', offline: true,
    sources: ['NIST 测量不确定度资料'],
  },
  {
    id: 'kb-pendulum', domain: '物理', title: '单摆与重力加速度',
    aliases: ['单摆', '摆长', '周期', '重力加速度'],
    summary: '小角度单摆的摆长定义、多周期计时与误差分析。',
    detail: '摆角保持较小，从平衡位置同一方向计时，多周期计时可减小启停误差；摆长通常测到摆球质心。',
    origin: 'SD 卡 /LG/KB/PHYS.JL', version: '2026.08', offline: true,
    sources: ['高校基础物理实验资料'],
  },
  {
    id: 'kb-chem-sds', domain: '化学', title: '安全数据表与危险识别',
    aliases: ['SDS', 'MSDS', '危险象形图', '禁配物'],
    summary: '按具体试剂和厂商查阅安全数据表，识别防护、禁配与废弃要求。',
    detail: '先确认试剂完整名称、浓度、用量和厂商。通用卡片不能替代产品 SDS；信息不全时只帮助查表，不给出混配步骤。',
    origin: 'SD 卡 /LG/KB/CHEM.JL', version: '2026.08', offline: true,
    sources: ['GHS', '产品安全数据表'],
  },
  {
    id: 'kb-titration', domain: '化学', title: '酸碱滴定',
    aliases: ['酸碱滴定', '终点', '等当点', '滴定管'],
    summary: '标准液、滴定读数、终点判断和过程记录的基础规范。',
    detail: '先确认待测物、标准液、浓度范围和 SDS。滴定管先润洗、排除尖嘴气泡并记录初末读数；接近终点时逐滴混合。',
    origin: 'SD 卡 /LG/KB/CHEM.JL', version: '2026.08', offline: true,
    sources: ['高校基础化学实验资料'],
  },
];

const topicIds = {
  '函数发生器与示波器': 'kb-scope-fg',
  '波形发生电路': 'kb-wavegen',
  '暂态与谐振': 'kb-transient',
  '滤波器': 'kb-filter',
  '传感器与校准': 'kb-sensor',
  '测量与不确定度': 'kb-uncertainty',
  '单摆与重力加速度': 'kb-pendulum',
  '安全数据表与危险识别': 'kb-chem-sds',
  '酸碱滴定': 'kb-titration',
};

const parseDiagnostics = [];
const seenKnowledgeIds = new Set();

function addDiagnostic(file, line, code, message, id = null) {
  parseDiagnostics.push({ file, line, code, message, ...(id ? { id } : {}) });
}

function nonEmptyString(value) {
  return typeof value === 'string' ? value.trim() : '';
}

function normalizeAliases(value) {
  if (value == null || value === '') return [];
  if (typeof value === 'string') {
    return value.split('|').map((alias) => alias.trim()).filter(Boolean);
  }
  if (Array.isArray(value) && value.every((alias) => typeof alias === 'string')) {
    return value.map((alias) => alias.trim()).filter(Boolean);
  }
  return null;
}

function normalizeSources(value) {
  if (value == null) return [];
  if (!Array.isArray(value) || !value.every((source) => typeof source === 'string')) return null;
  return value.map((source) => source.trim()).filter(Boolean);
}

function parseJsonl(raw, file) {
  if (typeof raw !== 'string') {
    addDiagnostic(file, 0, 'invalid_file', '知识库内容不是文本，已跳过整个文件');
    return [];
  }

  const cards = [];
  raw.split(/\r?\n/).forEach((sourceLine, index) => {
    const lineNumber = index + 1;
    const line = sourceLine.trim();
    if (!line) return;

    let item;
    try {
      item = JSON.parse(line);
    } catch (error) {
      addDiagnostic(file, lineNumber, 'invalid_json', `JSON 解析失败：${error.message}`);
      return;
    }

    if (!item || typeof item !== 'object' || Array.isArray(item)) {
      addDiagnostic(file, lineNumber, 'invalid_record', '卡片必须是 JSON 对象');
      return;
    }

    const domain = nonEmptyString(item.domain);
    const topic = nonEmptyString(item.topic);
    const detail = nonEmptyString(item.card);
    if (!domain || !topic || !detail) {
      addDiagnostic(file, lineNumber, 'missing_required_field', '缺少有效的 domain、topic 或 card 字段');
      return;
    }

    const aliases = normalizeAliases(item.aliases);
    if (aliases === null) {
      addDiagnostic(file, lineNumber, 'invalid_aliases', 'aliases 必须是竖线分隔字符串或字符串数组');
      return;
    }

    const sources = normalizeSources(item.sources);
    if (sources === null) {
      addDiagnostic(file, lineNumber, 'invalid_sources', 'sources 必须是字符串数组');
      return;
    }

    const hasExplicitId = Object.prototype.hasOwnProperty.call(item, 'id');
    const explicitId = hasExplicitId ? nonEmptyString(item.id) : '';
    if (hasExplicitId && (!explicitId || explicitId.length > 128)) {
      addDiagnostic(file, lineNumber, 'invalid_id', 'id 必须是 1 到 128 个字符的非空字符串');
      return;
    }

    const fallbackId = `kb-${file.toLowerCase().replace(/\.jl$/i, '')}-${lineNumber}`;
    const id = explicitId || topicIds[topic] || fallbackId;
    const duplicateKey = id.toLocaleLowerCase('en-US');
    if (seenKnowledgeIds.has(duplicateKey)) {
      addDiagnostic(file, lineNumber, 'duplicate_id', '知识卡片 ID 重复，已跳过后出现的卡片', id);
      return;
    }

    seenKnowledgeIds.add(duplicateKey);
    cards.push({
      id,
      domain,
      title: topic,
      aliases,
      summary: `${detail.slice(0, 62)}${detail.length > 62 ? '…' : ''}`,
      detail,
      origin: `microSD /LG/KB/${file} · 第 ${lineNumber} 行`,
      version: '显式版本未提供',
      offline: true,
      sources,
      sourceLayer: 'microSD',
      line: lineNumber,
    });
  });

  return cards;
}

const mcuDraft = {
  ...legacyKnowledgeCards.find((card) => card.id === 'kb-mcu'),
  version: '教师草稿',
  origin: 'Web 草稿 · 尚未发布到 SD 卡',
  offline: false,
  sourceLayer: 'draft',
};

const publishedKnowledgeCards = [
  ...parseJsonl(elecRaw, 'ELEC.JL'),
  ...parseJsonl(physRaw, 'PHYS.JL'),
  ...parseJsonl(chemRaw, 'CHEM.JL'),
  ...parseJsonl(middleSchoolRaw, 'MIDDLE_SCHOOL.JL'),
  ...parseJsonl(embedRaw, 'EMBED.JL'),
];

const draftKnowledgeCards = [];
const draftId = nonEmptyString(mcuDraft.id);
if (!draftId) {
  addDiagnostic('Web 草稿', 0, 'invalid_id', '草稿知识卡片缺少有效 ID');
} else if (seenKnowledgeIds.has(draftId.toLocaleLowerCase('en-US'))) {
  addDiagnostic('Web 草稿', 0, 'duplicate_id', '草稿知识卡片 ID 与已发布卡片重复，已跳过草稿', draftId);
} else {
  seenKnowledgeIds.add(draftId.toLocaleLowerCase('en-US'));
  draftKnowledgeCards.push(mcuDraft);
}

export const knowledgeCards = [...publishedKnowledgeCards, ...draftKnowledgeCards];

// Consumers may surface these diagnostics in a teacher/admin view. A malformed
// line never escapes module initialization, so one bad card cannot crash the app.
export const knowledgeDiagnostics = Object.freeze(
  parseDiagnostics.map((diagnostic) => Object.freeze({ ...diagnostic })),
);

export const knowledgeStats = {
  published: knowledgeCards.filter((card) => card.sourceLayer === 'microSD').length,
  drafts: knowledgeCards.filter((card) => card.sourceLayer === 'draft').length,
  files: 5,
};

export const experimentTemplates = [
  {
    id: 'blank', category: '通用', title: '自定义实验', duration: 45,
    goal: '由学生或教师定义实验目的、步骤、数据字段和报告结构。',
    instruments: ['按需填写'],
    steps: ['确认实验目的与安全边界', '准备仪器与材料', '执行并记录实验过程', '分析数据与异常', '形成结论与报告'],
    dataSources: ['manual', 'p4'], dataFields: ['观察现象', '关键测量值'], linkedKnowledgeIds: [],
  },
  {
    id: 'rc-lowpass', category: '电子', title: '一阶 RC 低通滤波实验', duration: 50,
    goal: '用真实读数核对一阶 RC 低通电路的截止频率，区分理论计算与手动测量结果。',
    instruments: ['函数发生器', '示波器或万用表', 'RC 实验电路'],
    steps: ['核对元件标称值并计算理论截止频率', '确认公共地、探头倍率和小信号输入', '在低频、截止附近和高频分别读取输入输出', '记录频率、输入与输出幅值', '比较理论值与实测值并分析误差'],
    dataSources: ['manual', 'p4'], dataFields: ['电阻 R', '电容 C', '频率 f', '输入电压', '输出电压'], linkedKnowledgeIds: ['kb-scope-fg', 'kb-filter', 'kb-university-rc'],
  },
  {
    id: 'instrument-wave', category: '电子', title: '函数发生器与示波器基础实验', duration: 35,
    goal: '掌握信号源与示波器的安全连接、触发、幅值和周期测量。',
    instruments: ['函数发生器', '双通道示波器', '探头'],
    steps: ['确认公共地和探头倍率', '设置测试信号', '稳定触发并观察波形', '记录频率与幅值', '分析误差并总结'],
    dataSources: ['manual', 'p4'], dataFields: ['设定频率', '实测频率', '峰峰值', '周期'], linkedKnowledgeIds: ['kb-scope-fg', 'kb-uncertainty'],
  },
  {
    id: 'sensor-baseline', category: '电子', title: '环境传感器响应与基线实验', duration: 40,
    goal: '观察传感器预热、稳定基线、环境偏移与响应时间。',
    instruments: ['P4 中控', 'S3 传感节点'],
    steps: ['确认传感节点状态', '等待预热与基线稳定', '记录初始环境', '进行安全的受控变化', '比较响应与恢复过程', '形成结论'],
    dataSources: ['p4'], dataFields: ['温度', '湿度', '二氧化碳', '烟雾原始值', '基线偏移'], linkedKnowledgeIds: ['kb-sensor', 'kb-uncertainty'],
  },
  {
    id: 'mcu-bringup', category: '嵌入式', title: '开发板上电与串口日志实验', duration: 40,
    goal: '按分层方法完成开发板供电、串口枚举、启动日志和最小功能验证。',
    instruments: ['目标开发板', 'USB 数据线', '电脑串口工具'],
    steps: ['确认板型与接口', '连接并检查枚举', '读取完整启动日志', '运行最小示例', '记录异常与排查过程', '生成上手报告'],
    dataSources: ['manual', 'p4'], dataFields: ['板卡型号', '串口号', '波特率', '关键日志', '验证结果'], linkedKnowledgeIds: ['kb-mcu'],
  },
  {
    id: 'pendulum', category: '物理', title: '单摆周期与重力加速度', duration: 45,
    goal: '通过多周期计时测量单摆周期，自动计算重力加速度，并用真实测量数据分析误差。',
    instruments: ['单摆装置', '刻度尺', '计时工具'],
    steps: ['确认摆长定义并测到摆球质心', '控制小摆角并选择计时周期数', '进行第一组多周期计时', '重复记录至少三组数据', '核对单位并自动计算重力加速度', '分析误差并生成报告'],
    dataSources: ['manual', 'p4', 'evidence'], dataFields: ['摆长', '周期数', '总时间', '周期', '重力加速度'], linkedKnowledgeIds: ['kb-pendulum', 'kb-uncertainty'],
    analysisType: 'pendulum-g',
    recordSchema: [
      { id: 'length_cm', label: '摆长', unit: 'cm', type: 'number', min: 1, required: true, hint: '从悬点量至摆球质心' },
      { id: 'cycles', label: '计时周期数', unit: '次', type: 'number', min: 5, required: true, defaultValue: 20, hint: '建议 20 至 50 次' },
      { id: 'total_time_s', label: '总时间', unit: 's', type: 'number', min: 0.1, required: true, hint: '从同一方向通过平衡位置开始和结束' },
      { id: 'note', label: '本组观察', type: 'text', required: false, hint: '例如：摆角小、计时稳定' },
    ],
  },
  {
    id: 'bulb-power', category: '物理', title: '伏安法测小灯泡电功率', duration: 40,
    goal: '记录小灯泡在不同电压下的电压与电流，计算实际功率并解释亮度变化。',
    instruments: ['低压电源', '电压表', '电流表', '滑动变阻器', '额定低压小灯泡'],
    steps: ['断电检查电路、量程和滑动变阻器初始位置', '闭合电路后缓慢调节电压', '记录额定电压附近及其他工作点的 U、I 与亮度', '计算各组 P=UI', '比较实际功率与额定状态并形成结论'],
    dataSources: ['manual', 'p4'], dataFields: ['电压 U', '电流 I', '亮度现象', '电功率 P'], linkedKnowledgeIds: ['kb-bulb-power', 'kb-ohm-law', 'kb-uncertainty'],
  },
  {
    id: 'density', category: '物理', title: '测量固体和液体的密度', duration: 35,
    goal: '用质量和体积的真实读数计算密度，并区分规则与不规则物体的测量路径。',
    instruments: ['天平', '量筒', '细线', '待测固体或液体'],
    steps: ['检查量筒量程、分度值和天平调零', '记录质量', '按对象选择几何测量或排水法读取体积', '计算密度并保留单位', '分析读数、气泡和挂壁带来的误差'],
    dataSources: ['manual', 'p4'], dataFields: ['质量 m', '初始体积', '末体积', '体积 V', '密度 ρ'], linkedKnowledgeIds: ['kb-density', 'kb-uncertainty'],
  },
  {
    id: 'lens-imaging', category: '物理', title: '探究凸透镜成像规律', duration: 40,
    goal: '改变物距并记录像距、像的正倒与大小，归纳凸透镜成像规律。',
    instruments: ['凸透镜', '蜡烛或发光物', '光屏', '刻度尺'],
    steps: ['调节三者同高并保证光具座同轴', '从大于两倍焦距的物距开始实验', '移动光屏至像最清晰并记录物距、像距和像的性质', '重复不同物距的测量', '整理成像规律与误差来源'],
    dataSources: ['manual', 'p4'], dataFields: ['物距 u', '像距 v', '像的正倒', '像的大小', '清晰度'], linkedKnowledgeIds: ['kb-convex-lens', 'kb-uncertainty'],
  },
  {
    id: 'series-parallel', category: '物理', title: '探究串、并联电路的电流规律', duration: 35,
    goal: '在安全低压条件下记录不同位置的电流读数，归纳串联和并联电路的规律。',
    instruments: ['低压电源', '电流表', '开关', '小灯泡或定值电阻', '导线'],
    steps: ['断电连接并确认电流表量程和极性', '测量串联电路各处电流', '重构并联电路并分别测干路和支路电流', '记录每组读数', '比较数据并解释闭合前后检查的重要性'],
    dataSources: ['manual', 'p4'], dataFields: ['连接方式', '测量位置', '电流 I', '现象'], linkedKnowledgeIds: ['kb-series-parallel', 'kb-ohm-law'],
  },
  {
    id: 'solution-prep', category: '化学', title: '一定质量分数溶液的配制', duration: 35,
    goal: '按教师指定试剂与浓度，完成称量、溶解、转移和标签记录；不自行推断试剂安全条件。',
    instruments: ['天平', '烧杯', '玻璃棒', '量筒', '教师指定试剂与 SDS'],
    steps: ['核对教师给出的试剂、浓度、用量与安全数据', '称量或量取并记录原始读数', '按指导完成溶解和转移', '记录配制量、外观和标签信息', '清洁器具并按要求处置残液'],
    dataSources: ['manual', 'p4'], dataFields: ['溶质质量', '溶液质量或体积', '目标浓度', '外观现象', '标签信息'], linkedKnowledgeIds: ['kb-solution-prep', 'kb-chem-sds'],
  },
  {
    id: 'titration', category: '化学', title: '酸碱滴定过程记录', duration: 55,
    goal: '规范记录滴定初末读数、终点现象和计算过程，并关联安全依据。',
    instruments: ['滴定管', '锥形瓶', '移液工具', '指定试剂及 SDS'],
    steps: ['核对试剂与 SDS', '检查并润洗器具', '记录初始读数', '逐滴滴定并观察终点', '记录末读数与计算', '整理废液和报告'],
    dataSources: ['manual', 'p4', 'evidence'], dataFields: ['初始读数', '末读数', '消耗体积', '终点现象', '计算结果'], linkedKnowledgeIds: ['kb-chem-sds', 'kb-titration', 'kb-uncertainty'],
  },
  {
    id: 'opamp-invert', category: '电子', title: '运放反相比例电路', duration: 55,
    goal: '测量运放反相放大电路的增益，核对理论值与实测值并分析误差来源。',
    instruments: ['双电源运放实验板', '函数发生器', '双通道示波器', '万用表'],
    steps: ['确认运放型号、供电与引脚', '计算理论增益并选择输入输出电阻', '断电接线并放置电源去耦电容', '输入小幅度正弦信号并记录输入输出波形', '测量多个频率下的增益', '比较理论与实测并分析误差'],
    dataSources: ['manual', 'p4', 'scpi'], dataFields: ['输入电压', '输出电压', '频率', '理论增益', '实测增益'], linkedKnowledgeIds: ['kb-university-opamp', 'kb-scope-fg', 'kb-uncertainty'],
  },
  {
    id: 'rc-transient', category: '电子', title: '一阶 RC 暂态与时间常数', duration: 45,
    goal: '用方波激励观察 RC 充放电，实测时间常数并与理论值比较。',
    instruments: ['函数发生器', '双通道示波器', 'RC 实验电路'],
    steps: ['核对电阻电容标称值并计算时间常数', '设置方波信号并确认公共地', '观察充放电波形并确定时间常数', '记录理论值与实测值', '改变元件参数重复测量', '分析探头负载与误差'],
    dataSources: ['manual', 'p4', 'scpi'], dataFields: ['电阻 R', '电容 C', '理论时间常数', '实测时间常数', '方波频率'], linkedKnowledgeIds: ['kb-transient', 'kb-scope-fg'],
  },
  {
    id: 'rlc-resonance', category: '电子', title: 'RLC 串联谐振测量', duration: 60,
    goal: '扫描频率测量串联谐振曲线，确定谐振频率并比较理论与实测。',
    instruments: ['函数发生器', '双通道示波器', 'RLC 实验电路', '万用表'],
    steps: ['核对元件参数并计算理论谐振频率', '小信号连接并确认公共地', '在谐振频率附近扫频记录电流', '找到谐振点并记录幅值与相位', '比较理论与实测谐振频率', '分析品质因数与误差'],
    dataSources: ['manual', 'p4', 'scpi'], dataFields: ['电阻 R', '电感 L', '电容 C', '理论谐振频率', '实测谐振频率', '谐振电流'], linkedKnowledgeIds: ['kb-transient', 'kb-scope-fg', 'kb-uncertainty'],
  },
  {
    id: 'bridge-resistor', category: '物理', title: '惠斯通电桥测电阻', duration: 50,
    goal: '用惠斯通电桥测量未知电阻，理解电桥平衡条件与灵敏度。',
    instruments: ['惠斯通电桥或分压电路', '检流计', '直流电源', '未知电阻', '标准电阻箱'],
    steps: ['确认电源与检流计连接', '选择合适比例臂并粗调', '细调比较臂使检流计指零', '记录各臂数值并计算未知电阻', '换量程重复测量取平均', '分析接触电阻与灵敏度'],
    dataSources: ['manual', 'p4'], dataFields: ['比例臂', '比较臂', '未知电阻', '电桥平衡状态'], linkedKnowledgeIds: ['kb-bridge', 'kb-uncertainty'],
  },
  {
    id: 'sound-speed', category: '物理', title: '声速测量（驻波法）', duration: 50,
    goal: '用驻波法测量声波波长并计算声速，理解换能器与波长关系。',
    instruments: ['超声换能器', '信号发生器', '示波器', '读数尺'],
    steps: ['确认换能器与信号源匹配频率', '设置合适信号幅度', '移动接收器记录相邻极大位置', '计算半波长与声速', '重复测量取平均', '分析温度与回差影响'],
    dataSources: ['manual', 'p4'], dataFields: ['信号频率', '相邻极大间距', '波长', '声速'], linkedKnowledgeIds: ['kb-sound-speed', 'kb-uncertainty'],
  },
  {
    id: 'embedded-gpio', category: '嵌入式', title: '开发板 GPIO 与 PWM 输出', duration: 50,
    goal: '掌握开发板 GPIO 输入输出与 PWM 调光，验证引脚与占空比。',
    instruments: ['目标开发板', '面包板', 'LED 与限流电阻', '按键', '示波器'],
    steps: ['确认引脚与供电电压', '点亮 LED 并验证输出', '读取按键并加去抖', '用 PWM 调节 LED 亮度', '示波器观察占空比变化', '记录并总结'],
    dataSources: ['manual', 'p4'], dataFields: ['引脚号', '占空比', '频率', '现象'], linkedKnowledgeIds: ['kb-mcu', 'kb-embedded-gpio', 'kb-embedded-pwm'],
  },
];

export const findTemplate = (id) => experimentTemplates.find((item) => item.id === id) || experimentTemplates[0];
export const findKnowledgeCard = (id) => knowledgeCards.find((item) => item.id === id);
