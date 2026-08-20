#!/usr/bin/env node
'use strict';
const fs = require('fs');
const cli = require('./node_modules/lv_font_conv/lib/cli');

const rawSymbols = fs.readFileSync('font_symbols.txt', 'utf8');
// Small, deliberate set for the first physics/chemistry SD knowledge pack.
// Do not ingest every SD-card paragraph into the firmware font: the app
// partition has limited headroom and the screen only renders key summaries.
const domainSymbols = '霍衍瓶滴淀紫萃谱蒸馏熔尖拌搅槽污泡浸潮焓璃皿碱几副拧栅械植滞疗胀膨萨螺轴迈阑';
// ASR text and the one-line Agent summary are dynamic. Source scanning alone
// cannot see colloquial words spoken at runtime, so supplement it with a
// compact high-frequency conversation set instead of embedding all CJK.
const conversationalSymbols =
    '嘛呢吗呀吧啊哦嗯哈哎哟诶啥咋呃唔喔嘿哇呗喽咧呐甭蛮挺瞅竟么什干嘛怎么为什么哪个哪儿这里那里谁刚才现在等一下' +
    '帮我告诉解释说明聊天对话追问回答理解意思意图原因原理目的作用方法步骤比较' +
    '可以不行能不能会不会有没有要不要需不需要应该可能如果然后还有继续停止开始' +
    '打开关闭查询生成执行取消确认重试稍后完成失败成功超时断开连接网络' +
    '实验电路信号波形频率幅度相位周期示波器发生器万用表电源接地限流调试测量现象' +
    '单稳态多谐振荡触发阈值放电脉冲定时阻容去耦复位引脚输出负载发光二极管面包板' +
    '峰峰值千赫兹纳法微法欧姆占空比偏置耦合探头倍率公共参考地阶段目标器材验收排障' +
    '安全危险风险警告巡检传感器温度湿度烟雾二氧化碳风扇蜂鸣器日报简报现场状态保障';
// Legacy mojibake that once entered font_symbols.txt. Keep it out of flash
// even before that historical symbol file is fully curated.
const ignoredMojibake = new Set(Array.from('鍊鍒鍖鍥鎬鎸鐘鐜鐨鐮鑴閫闀锛璇'));
const sourceFiles = [
    'main/main.c',
    'components/llm_client/llm_client.c',
    'components/llm_client/lab_experiment_kb.c',
    'components/ui_manager/ui_manager.c',
    'components/ui_manager/include/ui_manager.h',
    'components/project_config/include/project_config.h',
    'components/safety_engine/include/scene_recognizer.h',
];
let sourceSymbols = '';
for (const file of sourceFiles) {
    if (fs.existsSync(file)) {
        sourceSymbols += fs.readFileSync(file, 'utf8');
    }
}
const symbols = Array.from(new Set(
    Array.from((rawSymbols + domainSymbols + conversationalSymbols + sourceSymbols).replace(/\s+/g, ''))
        .filter(ch => {
            if (ignoredMojibake.has(ch)) return false;
            const cp = ch.codePointAt(0);
            return (cp >= 0x2e80 && cp <= 0x9fff) ||
                   (cp >= 0xff00 && cp <= 0xffef) ||
                   cp === 0x00b7 ||
                   '℃%：；，。、！？（）【】+-/·→'.includes(ch);
        })
)).join('');
console.log(`Symbols: ${symbols.length} unique chars`);

async function gen(size) {
    const out = `components/ui_manager/lv_font_chinese_${size}.c`;
    console.log(`Generating ${size}px...`);
    const args = [
        '--bpp','4',
        '--size',String(size),
        '--font','C:/Windows/Fonts/simhei.ttf',
        '--range','32-127',
        '--symbols',symbols,
        // Merge FontAwesome glyphs for LV_SYMBOL_WIFI/OK/CLOSE/WARNING/BELL/SETTINGS
        '--font','managed_components/lvgl__lvgl/scripts/built_in_font/FontAwesome5-Solid+Brands+Regular.woff',
        '-r','0xF00C,0xF00D,0xF013,0xF071,0xF0F3,0xF1EB',
        '--format','lvgl',
        '--no-compress',   // LVGL 9: plain bitmap avoids CJK decompress bug
        '--no-prefilter',
        '--lv-font-name',`lv_font_chinese_${size}`,
        '--no-kerning',
        '-o',out
    ];
    await cli.run(args);
    let c = fs.readFileSync(out,'utf8');
    c = c.replace(/#ifdef LV_LVGL_H_INCLUDE_SIMPLE\n#include "lvgl\.h"\n#else\n#include "lvgl\/lvgl\.h"\n#endif/g, '#include "lvgl.h"');
    fs.writeFileSync(out, c);
    console.log(`  ${out} = ${fs.statSync(out).size} bytes`);
}

(async () => { await gen(16); await gen(20); console.log('Done.'); })().catch(e => { console.error(e.message); process.exit(1); });
