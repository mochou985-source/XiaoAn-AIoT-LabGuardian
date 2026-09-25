#include "lab_experiment_kb.h"

#include <stdbool.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_log.h"
#include "storage_manager.h"

static const char *TAG = "LabKB";

#define SD_KB_LINE_MAX       4096
#define SD_KB_MAX_FILES      24
#define SD_KB_MAX_FILE_LINES 256
/* Keep the directory-sort buffer bounded.  Longer names cannot be opened by
 * this compact SD knowledge loader anyway, and must never be silently
 * truncated into a different file name. */
#define SD_KB_FILE_NAME_MAX  96

static volatile bool s_sd_ready_seen;

typedef struct {
    const char *topic;
    const char *aliases; /* aliases are separated with | */
    const char *card;
} experiment_card_t;

/*
 * These are deliberately compact retrieval cards, not complete lab manuals.
 * Values are conservative teaching starting points and never override the
 * actual experiment guide or a component/instrument data sheet.
 */
static const experiment_card_t s_cards[] = {
    {
        "初中/测量平均速度",
        "测量平均速度|平均速度实验|小车平均速度|斜面小车|测速度",
        "【八年级·测量平均速度】先确认路程s、计时区间和起止位置；只记录实际读数，不替学生补数据。"
        "每组填写路程和时间，系统按v=s除以t计算平均速度，并保留单位换算过程。至少做三组；结果不同先查起止线、秒表反应时间和小车是否从同一位置释放。"
        "小安应先追问缺少的路程或时间，再给出表格、平均值和误差分析；斜面要固定，轨道末端留出缓冲区。"
    },
    {
        "初中/伏安法测小灯泡电功率",
        "测量小灯泡电功率|小灯泡电功率|伏安法测功率|伏安法小灯泡|灯泡额定功率",
        "【九年级·伏安法测小灯泡电功率】仅用于低压教学电路。先读灯泡额定电压和额定电流，电流表串联、电压表并联在灯泡两端，滑动变阻器接入最大阻值后再闭合开关。"
        "每组记录灯泡两端电压U、电流I和亮度现象；程序按P=U乘I计算功率，并标注低于、接近或高于额定电压，不能把不同电压下的功率简单求平均当额定功率。"
        "电流异常大、灯泡明显过亮或无读数时立即断开开关，优先检查量程、表笔插孔、滑动变阻器和接线。"
    },
    {
        "初中/串并联电路电流规律",
        "串联电路电流|并联电路电流|探究电流规律|测干路电流|测支路电流",
        "【九年级·串并联电路电流规律】只使用低压电源。先画出电路图并标注测量位置；电流表必须串入待测支路，换测量位置前先断开开关。"
        "串联实验记录各位置电流，比较是否在误差范围内相等；并联实验记录干路与各支路电流，比较干路是否约等于支路之和。"
        "报告必须保留原始读数和量程；偏差先查表笔插孔、量程、接触不良和支路连接，禁止把电流表直接并在电源两端。"
    },
    {
        "初中/凸透镜成像",
        "凸透镜成像|测焦距|光屏成像|物距像距|蜡烛成像",
        "【八年级·凸透镜成像】先在同一水平高度调好蜡烛、凸透镜和光屏，移动光屏直到像最清晰；记录物距u、像距v、像的正倒、大小和虚实。"
        "当物距大于二倍焦距时应得到倒立缩小实像；在焦距与二倍焦距之间时通常为倒立放大实像。若光屏接不到像，不要直接写结论，先检查物距、光屏位置和三者是否共轴。"
        "小安只根据已记录的u、v与现象生成结论；光源较热时由教师确认防烫。"
    },
    {
        "高中拓展/单摆法测重力加速度",
        "单摆测重力加速度|单摆法测g|重力加速度实验|测量重力加速度|摆长周期",
        "【高中拓展·单摆法测重力加速度】摆长L应量到摆球质心，摆角保持小，从平衡位置同一方向开始计时。每组记录L、振动次数N和总时间t，程序先算周期T=t除以N，再算g=四倍圆周率平方乘L除以T平方。"
        "建议对多个摆长重复测量，并以T平方对L作线性拟合；报告给出各组g、平均值、相对误差和数据散布，不能由大模型编造读数。"
        "结果偏差优先分析摆长定义、计时周期数、摆角和空气阻力；MaixCAM Pro只保存实验现场证据图，不宣称用图像精确测摆周期。"
    },
    {
        "初中/粗盐提纯",
        "粗盐提纯|溶解过滤蒸发|食盐提纯|过滤蒸发实验",
        "【九年级·粗盐提纯】本卡只辅助记录和解释，不替代教师的试剂、加热与废液要求。按课堂指导书记录粗盐质量、溶解现象、过滤后滤液状态、蒸发观察和所得固体质量。"
        "报告可计算回收率并区分实验损失与杂质去除；若出现玻璃器皿破裂、液体飞溅或加热异常，应停止并通知教师。"
    },
    {
        "初中/二氧化碳制取与性质",
        "二氧化碳制取|二氧化碳性质|检验二氧化碳|石灰水变浑浊",
        "【九年级·二氧化碳制取与性质】只能在教师已确认试剂、装置、用量和通风条件后辅助观察记录；不根据通用知识给出未知试剂混配或自行制气方案。"
        "按指导书记录装置气密性检查、收集方式、检验现象和结论依据，例如澄清石灰水的现象；报告明确写观察到的现象与可支持的结论，不能把推测当作事实。"
        "发生泄漏、刺激性气味、异常压力或试剂不明时立即停止，交由教师处理。"
    },
    {
        "初中信息/开发板基础实验",
        "ESP32开发板|开发板点灯|串口监视器|单片机入门|PWM调光|MSPM0开发板|STM32开发板",
        "【初中信息科技·开发板基础实验】先确认具体板型、供电方式、官方示例和串口端口；不把不同开发板的引脚号、下载方式或电平标准混用。"
        "基础点灯或PWM实验按“连接—编译—下载—串口日志—现象—排错”记录：记录程序版本、端口、下载结果、LED现象和报错原文。"
        "小安可以把真实串口日志和学生填写的现象整理成报告，但不能在未确认硬件型号时猜测接线或直接指导外部电源连接。"
    },
    {
        "函数发生器与示波器",
        "信号发生器|信号发生气|信号发声器|函数发生器|函数发声器|示波器|示波气|示波机|波形不稳|幅值翻倍|触发电平|占空比",
        "【函数发生器与示波器】若用户只说“信号发生器实验”，先问：是使用台式函数发生器测试电路，还是搭建波形发生电路？"
        "若是使用仪器，可从正弦波一千赫兹、一伏峰峰值、零偏置开始，发生器负载先核对为高阻，示波器先用十倍探头和直流耦合。"
        "仅指导隔离低压教学电路。输出关闭时先确认公共参考地，再接线后开启输出；普通台式发生器低端和示波器地夹常接保护地，只能接已确认的电路地，不能夹到市电一次侧或高边。"
        "周期应约一毫秒。幅值约翻倍常由五十欧与高阻设置不一致；波形漂移先查触发源、边沿和触发电平；无波形先查输出开关、探头倍率和公共地。"
    },
    {
        "波形发生电路",
        "搭建信号发生器|搭建信号发生气|设计信号发生器|波形发生实验|波形方程实验|波发生实验|剥花生实验|播放三实验|播放三电路|播放发生实验|播形实验|波行实验|波发生器|波形发生器|波形发生电路|正弦波发生器|方波发生器|文氏桥|不起振|削顶",
        "【波形发生电路】若用户只说波形发生实验，先自然确认：是搭建波形发生电路，还是使用函数发生器输出波形？确认要搭电路后，再问目标波形和供电电压。方波入门可选五五五多谐振器；正弦波入门可选运放文氏桥。"
        "文氏桥可用十千欧与十纳法作为起点，理论频率约一点五九千赫兹；非反相闭环增益需接近三，略高才易起振并要有稳幅措施。"
        "先确认运放型号、供电范围、输入共模和输出摆幅；单电源电路还要建立合适的中点参考，不能照搬双电源接法。"
        "不起振查供电、反馈极性、增益和阻容接法；严重削顶通常是增益过高、偏置不对或没有稳幅。"
    },
    {
        "二极管与整流",
        "二极管|伏安特性|半波整流|桥式整流|限幅|钳位|滤波电容|纹波",
        "【二极管与整流】断电后先用万用表二极管档确认极性，再串入约一千欧限流电阻，从小幅度低频正弦信号开始观察导通前后波形。"
        "桥式整流只使用隔离低压交流源，滤波电容必须核对极性和耐压。全波纹波频率是输入频率的两倍。"
        "没有整流效果先查二极管方向和输入是否超过导通区；纹波大先查电容、负载和是否缺失半个周期。普通示波器地夹可能改变桥式电路，不能随意夹接。"
    },
    {
        "发光二极管基础",
        "LED灯|LED|发光二极管|点亮LED|点亮发光二极管|限流电阻|LED闪烁",
        "【发光二极管基础】若用户只问怎样点亮发光二极管，默认先给最简单的隔离低压直流接法：电源正端经三百三十欧到一千欧限流电阻接正极，负极接电路地。"
        "先断电识别长脚或器件标记对应的正极，首次上电要限流；不亮先反向检查极性、限流电阻和公共地。"
        "只有用户明确要闪烁、调光或使用五五五时，才切换到五五五定时器或脉宽调制指导，不能把普通点亮问题默认扩展成完整振荡电路。"
    },
    {
        "三极管共射放大",
        "三极管|共射放大|静态工作点|集电极|基极偏置|放大倍数|单级放大",
        "【三极管共射放大】先问晶体管具体型号和供电。不能凭封装猜发射极、基极、集电极。"
        "断电检查偏置与电解电容极性；限流上电且不加交流时，先测基极、发射极、集电极直流工作点，再输入一千赫兹、十到五十毫伏峰峰值的小正弦信号。"
        "共射输出应反相。输出恒高常是截止或无偏置，恒低常是饱和，一侧削顶说明工作点偏离可摆动中间区域。"
    },
    {
        "集成运放",
        "运放|反相放大|同相放大|加法器|减法器|比较器|虚短|虚地|输出饱和",
        "【集成运放】先问芯片型号、单双电源和供电电压，再确认引脚。反相放大可从输入电阻十千欧、反馈电阻二十千欧开始，理论增益负二，输入先用一千赫兹、零点二伏峰峰值。"
        "电源脚附近放零点一微法去耦；先测电源与输出直流，再加小信号。输出贴住电源轨先查反馈、虚拟中点和输入共模；高频失真查增益带宽和转换速率；无规律振荡查去耦与长导线。"
    },
    {
        "暂态与谐振",
        "充放电|时间常数|RC暂态|一阶电路|RLC|谐振|相位差",
        "【暂态与谐振】阻容暂态可用十千欧和零点一微法，时间常数约一毫秒；输入约一百赫兹方波，观察电容充放电。"
        "串联谐振可用一百欧、十毫亨、零点一微法作为教学起点，理论谐振约五千赫兹，从一半到两倍频率小幅扫频并测电阻两端电压代表电流。"
        "谐振时元件端电压可能放大，必须先小信号和限流；断电后给电容放电。偏差常来自元件容差、电感电阻、信号源内阻和探头负载。"
    },
    {
        "滤波器",
        "低通|高通|带通|截止频率|波特图|滤波器|三分贝",
        "【滤波器】先问滤波类型、目标截止频率和是否使用运放。阻容低通可从十千欧和十纳法开始，理论截止频率约一点五九千赫兹。"
        "保持输入一伏峰峰值，先测十分之一倍、截止点和十倍频率，再细扫；截止处幅值应约为通带的零点七零七倍。"
        "偏差要同时检查元件容差、发生器五十欧内阻、后级加载和探头倍率；有源滤波还要检查运放供电、共模、带宽和输出摆幅。"
    },
    {
        "数字逻辑",
        "与门|或门|非门|真值表|七四系列|译码器|计数器|流水灯|输出乱跳|按键抖动",
        "【数字逻辑】先问完整芯片型号和逻辑电压，不能把所有七四系列都当成同一供电。"
        "每片芯片电源旁放零点一微法去耦，输入用约十千欧上拉或下拉，发光二极管串三百三十欧到一千欧；先逐项验证真值表，再接时钟和计数链。"
        "随机跳变先查悬空输入、复位、使能和时钟；一次按键多次计数先做消抖；禁止把两个推挽输出直接相连。"
    },
    {
        "五五五定时器",
        "555|五五五|五五|NE555|NE 555|多谐振荡器|无稳态|单稳态|单稳|定时器|延时电路|方波|占空比|复位脚|触发脚|阈值脚|放电脚|输出脚|三号脚",
        "【五五五方波发生器】用户说“五五五输出方波”时，默认指导多谐振荡器；若给出目标频率，要帮他计算阻容值。先确认目标频率、供电电压、负载和是否要求占空比。普通方波不需要运放；R C滤波只在需要把方波变平滑或演示低通效果时才加，不能放在基本振荡核心里。"
        "标准接线：一脚接地，八脚接五伏，四脚复位接五伏，五脚经十纳法到地；二脚和六脚短接为电容节点，C从该节点到地；RA从五伏到七脚，RB从七脚到二六脚节点；三脚为输出。电源脚旁并零点一微法去耦。"
        "计算公式：频率f约等于一点四四除以RA加二倍RB后再乘C；占空比约等于RA加RB再除以RA加二倍RB。设计时先取RA不小于一千欧，再按频率选C：几赫兹用十微法，几十到几百赫兹用一微法或零点一微法，一千赫兹附近可用十纳法到一百纳法。然后用RB等于一点四四除以f乘C再减RA后除以二，最后换成常用电阻值并回算频率。"
        "演示例子：若要一千赫兹方波，可取RA一千欧、C十纳法，RB约七十一千欧，实际用六十八千欧或七十五千欧都可以，再告诉用户回算后的频率和占空比。三脚可接示波器，或串三百三十欧到一千欧接L E D。"
        "示波器设置：十倍探头、直流耦合、地夹接电路地，通道一接三脚；先设一毫秒每格、一伏每格。无波形先查八脚是否五伏、四脚是否高电平、二六脚电容是否充放电；常高或常低再查二脚六脚七脚、电容极性和RA是否误接为零。"
    },
    {
        "数模与模数转换",
        "ADC|DAC|模数转换|数模转换|采样|量化|分辨率|R-2R|参考电压",
        "【数模与模数转换】先问转换器位数、参考电压和芯片型号。四位电阻梯形网络可用十千欧与二十千欧、三点三伏参考，理想最小步进约零点二零六伏。"
        "模数实验先让电位器输入保持在零到参考电压内，记录理论码、实测码和误差；区分分辨率、精度、参考误差与噪声。"
        "数值跳动先查浮空输入和参考地噪声；整体偏低查源阻抗与采样时间；任何模拟输入都不能超过数据手册允许范围。"
    },
    {
        "电路定理验证",
        "基尔霍夫|叠加定理|戴维南|戴维宁|诺顿|等效电源|节点电压|网孔电流|电路定理",
        "【电路定理验证】先问实验要验证基尔霍夫、叠加还是戴维南等效，并确认使用隔离低压源以及各电阻标称值。"
        "先统一节点、回路和电流参考方向，再记录理论值与实测值。叠加只适用于线性电路；停用一个独立源时，应先关闭并断开真实仪器，再在实验电路中把理想电压源支路替换为短路、理想电流源支路替换为开路，受控源保持有效，绝不能直接短接台式电源输出端。"
        "戴维南实验先测开路电压；无受控源时可断开供电并停用独立源后测等效电阻，有受控源时应接入已知测试源计算电压电流比。偏差优先查参考方向、置零方式、仪表内阻和接触电阻。"
    },
    {
        "万用表与直流电源",
        "万用表|稳压电源|直流电源|限流上电|恒流模式|测电流|测电压|电阻档|蜂鸣档|表笔插孔",
        "【万用表与直流电源】仅指导隔离低压教学电路。先问要测电压、电流还是电阻。测电压并联且黑表笔接选定参考点；测电流必须断开支路后串联，并先用大电流档和正确插孔；测电阻或通断必须断电并给电容放电。测完电流立即把红表笔插回电压电阻孔。"
        "首次给未知电路上电时，先设正确电压和较小限流，确认输出关闭后接线，再开启输出观察电流。电源进入恒流模式说明负载电流达到限值，应先断电排查短路或负载，不能盲目调高限流。"
        "读数异常先查量程、表笔插孔、公共参考点和是否带电测阻；禁止把电流档直接并到电源两端。"
    },
    {
        "面包板搭建与排障",
        "面包板|跳线|接触不良|电路不通|怎么接线|搭电路|面包板中间断开|电源轨",
        "【面包板搭建与排障】先确认面包板孔组和两侧电源轨是否在中间断开，再按电源、输入、功能级、输出分区接线。"
        "每接完一级就用断电通断检查确认网络，不要一次搭完整块电路后才排障；集成电路跨中缝放置，每片电源脚附近放零点一微法去耦。"
        "限流上电后依次测电源轨、芯片电源脚、关键直流工作点和各级信号。间歇故障优先查松动跳线、孔位偏一列、公共地遗漏和长线串扰。"
    },
    {
        "晶体管特性",
        "三极管特性|输出特性曲线|输入特性曲线|场效应管|MOS管|莫斯管|栅极|漏极|转移特性",
        "【晶体管特性】先问器件完整型号、要测双极型三极管还是场效应管，以及允许的最大电压和电流；引脚和额定值必须查数据手册。"
        "双极型三极管的基极必须串电阻限制基极电流，集电极电源也要限流；场效应管先采取防静电措施并限制漏极电流，栅源电压不得超过手册范围。"
        "使用两个源前先确认输出是否隔离以及参考点，不能未经核对就把端子相连。从零开始逐点改变控制量，每次等待读数稳定再记录，不能超过安全工作区和耗散功率。"
        "画曲线时同时记录器件温度和实际端电压。曲线漂移先排查自热、限流状态、接线极性和仪表内阻；换接器件前必须断电。"
    },
    {
        "传感器与校准",
        "温湿度|光敏|热敏|压力传感器|气体传感器|传感器不变化|一直四百|校准|预热",
        "【传感器与校准】先问确切型号、接口、供电、预热时间和原始值。先验证芯片地址或标识与原始数据，再谈物理量和精度。"
        "稳定环境采集三十到六十个样本形成基线，再做受控阶跃响应；恒定默认值可能是读取失败后的占位，响应慢可能是滤波过重、封装惯性或安装位置，温度偏高还要查板内自热。"
        "气体传感器加热器可能需要较大电流，禁止用明火、可燃气体或溶剂随意测试。"
    },
    {
        "焊接与分级调试",
        "焊接|虚焊|短路|板子不工作|上电发热|焊桥|漏焊|烙铁",
        "【焊接与调试】不上电先查极性、芯片方向、焊桥和漏焊，再测电源与地是否低阻短路；限流上电后只检查各电源轨和异常发热，最后按电源、时钟复位、输入、各级输出逐级定位。"
        "焊接时同时加热焊盘与引脚，从对侧送锡，先移锡丝再移烙铁；保持通风、护目并使用烙铁架。上电电流过大时立即断电，优先查焊桥、反接和器件方向。"
    },
};

static size_t utf8_char_count(const char *text, size_t byte_len)
{
    if (!text) return 0;
    size_t chars = 0;
    for (size_t i = 0; i < byte_len && text[i];) {
        unsigned char lead = (unsigned char)text[i];
        size_t step = (lead < 0x80U) ? 1U :
                      ((lead & 0xE0U) == 0xC0U) ? 2U :
                      ((lead & 0xF0U) == 0xE0U) ? 3U :
                      ((lead & 0xF8U) == 0xF0U) ? 4U : 1U;
        if (i + step > byte_len) step = 1U;
        i += step;
        chars++;
    }
    return chars;
}

/* Exact substring matching remains deterministic and cheap on P4, but a
 * longer, more specific alias must beat a generic word such as "方波". */
static int alias_weighted_score(const char *text, const char *aliases,
                                unsigned *hit_count)
{
    if (hit_count) *hit_count = 0;
    if (!text || !aliases) return 0;

    int score = 0;
    const char *p = aliases;
    while (*p) {
        const char *end = strchr(p, '|');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len > 0 && len < 64) {
            char word[64];
            memcpy(word, p, len);
            word[len] = '\0';
            if (strstr(text, word)) {
                size_t chars = utf8_char_count(word, len);
                if (chars > 12) chars = 12;
                score += 16 + (int)chars * 4;
                if (strcmp(text, word) == 0) score += 32;
                if (hit_count) (*hit_count)++;
            }
        }
        if (!end) break;
        p = end + 1;
    }
    return score;
}

static const char *topic_leaf(const char *topic)
{
    if (!topic) return "";
    const char *slash = strrchr(topic, '/');
    return slash ? slash + 1 : topic;
}

static int topic_text_score(const char *user_text, const char *topic)
{
    const char *leaf = topic_leaf(topic);
    if (!user_text || !user_text[0] || !leaf[0] || !strstr(user_text, leaf)) {
        return 0;
    }
    size_t chars = utf8_char_count(leaf, strlen(leaf));
    if (chars > 12) chars = 12;
    return 12 + (int)chars * 4 + (strcmp(user_text, leaf) == 0 ? 24 : 0);
}

static int current_topic_score(const char *current_topic,
                               const char *candidate_topic)
{
    if (!current_topic || !current_topic[0] ||
            !candidate_topic || !candidate_topic[0]) {
        return 0;
    }
    if (strcmp(current_topic, candidate_topic) == 0) return 24;
    return strcmp(topic_leaf(current_topic), topic_leaf(candidate_topic)) == 0
           ? 24 : 0;
}

static bool same_topic(const char *left, const char *right)
{
    return left && right && left[0] && right[0] &&
           strcmp(topic_leaf(left), topic_leaf(right)) == 0;
}

static bool candidate_precedes(int score, bool from_sd,
                               const lab_experiment_kb_result_t *existing)
{
    if (score != existing->score) return score > existing->score;
    /* Preserve the old policy: an SD card wins a score tie so teachers can
     * override the built-in fallback without rebuilding firmware. */
    if (from_sd != existing->from_sd) return from_sd;
    return false; /* stable scan/file/line order for all remaining ties */
}

static void result_write(lab_experiment_kb_result_t *dst,
                         const char *topic, const char *card,
                         int score, unsigned alias_hits, bool from_sd)
{
    memset(dst, 0, sizeof(*dst));
    snprintf(dst->topic, sizeof(dst->topic), "%s", topic ? topic : "");
    snprintf(dst->card, sizeof(dst->card), "%s", card ? card : "");
    dst->score = score;
    dst->alias_hits = alias_hits;
    dst->from_sd = from_sd;
}

static void result_insert(lab_experiment_kb_result_t *results,
                          size_t limit, size_t *count,
                          const char *topic, const char *card,
                          int score, unsigned alias_hits, bool from_sd)
{
    if (!results || !count || limit == 0 || !topic || !topic[0] ||
            !card || !card[0] || score <= 0) {
        return;
    }

    size_t n = *count;
    for (size_t i = 0; i < n; ++i) {
        if (!same_topic(results[i].topic, topic)) continue;
        if (!candidate_precedes(score, from_sd, &results[i])) return;
        for (size_t j = i; j + 1 < n; ++j) results[j] = results[j + 1];
        n--;
        break;
    }

    size_t pos = 0;
    while (pos < n && !candidate_precedes(score, from_sd, &results[pos])) pos++;
    if (pos >= limit) {
        *count = n;
        return;
    }

    size_t new_count = n < limit ? n + 1 : n;
    for (size_t i = new_count; i > pos + 1; --i) {
        results[i - 1] = results[i - 2];
    }
    result_write(&results[pos], topic, card, score, alias_hits, from_sd);
    *count = new_count;
}

static bool has_jsonl_extension(const char *name)
{
    if (!name) return false;
    size_t len = strlen(name);
    return len > 3 && name[len - 3] == '.' &&
           (name[len - 2] == 'J' || name[len - 2] == 'j') &&
           (name[len - 1] == 'L' || name[len - 1] == 'l');
}

bool lab_experiment_kb_sd_ready(void)
{
    if (!storage_manager_is_available()) return false;
    /* This function is called by the LVGL button path; never stall the UI on
     * a concurrent evidence write.  Once observed, readiness is cached. */
    if (!storage_manager_acquire(50)) {
        return s_sd_ready_seen;
    }

    if (!storage_manager_is_available()) {
        storage_manager_release();
        return false;
    }

    bool ready = false;
    DIR *dir = opendir(STORAGE_MANAGER_KB_DIR);
    if (dir) {
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL) {
            if (has_jsonl_extension(entry->d_name)) {
                ready = true;
                break;
            }
        }
        closedir(dir);
    }
    storage_manager_release();
    if (ready) s_sd_ready_seen = true;
    return ready;
}

static int compare_file_names(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

static bool is_supported_domain(const char *domain)
{
    return domain && (strcmp(domain, "电子") == 0 ||
                      strcmp(domain, "物理") == 0 ||
                      strcmp(domain, "化学") == 0);
}

/*
 * SD format: one UTF-8 JSON object per line, kept deliberately simple so a
 * teacher can add a card without rebuilding firmware:
 * {"domain":"电子","topic":"滤波器","aliases":"低通|高通", "card":"..."}
 *
 * Only one line and one parsed object are resident at a time. This avoids
 * loading a large knowledge file into RAM while TLS/vision tasks are active.
 */
static void sd_kb_search(const char *user_text,
                         const char *current_topic,
                         lab_experiment_kb_result_t *results,
                         size_t limit,
                         size_t *result_count)
{
    if (!storage_manager_is_available()) return;
    if (!storage_manager_acquire(800)) {
        ESP_LOGW(TAG, "SD knowledge busy; use built-in fallback");
        return;
    }

    DIR *dir = opendir(STORAGE_MANAGER_KB_DIR);
    if (!dir) {
        storage_manager_release();
        return;
    }

    char file_names[SD_KB_MAX_FILES][SD_KB_FILE_NAME_MAX] = {{0}};
    unsigned file_count = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL && file_count < SD_KB_MAX_FILES) {
        if (!has_jsonl_extension(entry->d_name)) continue;
        size_t name_len = strnlen(entry->d_name, sizeof(file_names[0]));
        if (name_len == 0 || name_len >= sizeof(file_names[0])) {
            ESP_LOGW(TAG, "Skip overlong SD knowledge file name");
            continue;
        }
        memcpy(file_names[file_count], entry->d_name, name_len);
        file_names[file_count][name_len] = '\0';
        file_count++;
    }
    closedir(dir);
    qsort(file_names, file_count, sizeof(file_names[0]), compare_file_names);
    if (file_count > 0) s_sd_ready_seen = true;

    for (unsigned file_index = 0; file_index < file_count; ++file_index) {
        char path[192];
        snprintf(path, sizeof(path), "%s/%s", STORAGE_MANAGER_KB_DIR,
                 file_names[file_index]);
        FILE *f = fopen(path, "r");
        if (!f) continue;

        char line[SD_KB_LINE_MAX];
        unsigned line_count = 0;
        while (line_count++ < SD_KB_MAX_FILE_LINES && fgets(line, sizeof(line), f)) {
            bool had_newline = strchr(line, '\n') != NULL;
            size_t raw_len = strlen(line);
            while (raw_len > 0 && (line[raw_len - 1] == '\n' || line[raw_len - 1] == '\r')) {
                line[--raw_len] = '\0';
            }

            const char *p = line;
            if (raw_len >= 3 && (unsigned char)p[0] == 0xEF &&
                    (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) {
                p += 3;
            }
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '\0' || *p == '#') continue;

            /* Discard an oversized record instead of parsing a partial JSON line. */
            if (!had_newline && !feof(f)) {
                int ch;
                while ((ch = fgetc(f)) != '\n' && ch != EOF) {}
                ESP_LOGW(TAG, "Skip oversized KB record in %s line %u",
                         file_names[file_index], line_count);
                continue;
            }

            const char *parse_end = NULL;
            cJSON *root = cJSON_ParseWithOpts(p, &parse_end, true);
            if (!root || !cJSON_IsObject(root)) {
                ESP_LOGW(TAG, "Skip invalid KB JSON in %s line %u",
                         file_names[file_index], line_count);
                cJSON_Delete(root);
                continue;
            }
            const char *domain = cJSON_GetStringValue(cJSON_GetObjectItem(root, "domain"));
            const char *topic = cJSON_GetStringValue(cJSON_GetObjectItem(root, "topic"));
            const char *aliases = cJSON_GetStringValue(cJSON_GetObjectItem(root, "aliases"));
            const char *card = cJSON_GetStringValue(cJSON_GetObjectItem(root, "card"));
            if (!is_supported_domain(domain) || !topic || !topic[0] ||
                    !aliases || !aliases[0] || !card || !card[0]) {
                ESP_LOGW(TAG, "Skip incomplete/unsupported KB card in %s line %u",
                         file_names[file_index], line_count);
                cJSON_Delete(root);
                continue;
            }
            if (strlen(card) >= LAB_EXPERIMENT_CARD_MAX) {
                ESP_LOGW(TAG, "Skip long KB card in %s line %u (%u bytes, max %u)",
                         file_names[file_index], line_count,
                         (unsigned)strlen(card),
                         (unsigned)(LAB_EXPERIMENT_CARD_MAX - 1));
                cJSON_Delete(root);
                continue;
            }
            size_t full_topic_len = strlen(domain) + 1 + strlen(topic);
            if (full_topic_len >= LAB_EXPERIMENT_TOPIC_MAX) {
                ESP_LOGW(TAG, "Skip long KB topic in %s line %u",
                         file_names[file_index], line_count);
                cJSON_Delete(root);
                continue;
            }

            char full_topic[LAB_EXPERIMENT_TOPIC_MAX];
            snprintf(full_topic, sizeof(full_topic), "%s/%s", domain, topic);
            unsigned alias_hits = 0;
            int score = alias_weighted_score(user_text, aliases, &alias_hits) +
                        topic_text_score(user_text, full_topic) +
                        current_topic_score(current_topic, full_topic);
            result_insert(results, limit, result_count,
                          full_topic, card, score, alias_hits, true);
            cJSON_Delete(root);
        }
        fclose(f);
    }
    storage_manager_release();
}

size_t lab_experiment_kb_search(const char *user_text,
                                const char *current_topic,
                                lab_experiment_kb_result_t *results,
                                size_t max_results)
{
    if (!user_text || !user_text[0] || !results || max_results == 0) return 0;
    size_t limit = max_results < LAB_EXPERIMENT_KB_TOP_MAX
                   ? max_results : LAB_EXPERIMENT_KB_TOP_MAX;
    memset(results, 0, limit * sizeof(results[0]));

    size_t result_count = 0;
    for (size_t i = 0; i < sizeof(s_cards) / sizeof(s_cards[0]); ++i) {
        unsigned alias_hits = 0;
        int score = alias_weighted_score(user_text, s_cards[i].aliases,
                                         &alias_hits) +
                    topic_text_score(user_text, s_cards[i].topic) +
                    current_topic_score(current_topic, s_cards[i].topic);
        result_insert(results, limit, &result_count,
                      s_cards[i].topic, s_cards[i].card,
                      score, alias_hits, false);
    }

    sd_kb_search(user_text, current_topic, results, limit, &result_count);
    for (size_t i = 0; i < result_count; ++i) {
        ESP_LOGI(TAG, "Knowledge hit[%u]: %s score=%d aliases=%u source=%s",
                 (unsigned)i, results[i].topic, results[i].score,
                 results[i].alias_hits, results[i].from_sd ? "SD" : "built-in");
    }
    return result_count;
}

size_t lab_experiment_kb_join(const lab_experiment_kb_result_t *results,
                              size_t result_count,
                              char *out,
                              size_t out_size)
{
    if (!out || out_size == 0) return 0;
    out[0] = '\0';
    if (!results || result_count == 0) return 0;
    if (result_count > LAB_EXPERIMENT_KB_TOP_MAX) {
        result_count = LAB_EXPERIMENT_KB_TOP_MAX;
    }

    size_t used = 0;
    for (size_t i = 0; i < result_count; ++i) {
        if (!results[i].topic[0] || !results[i].card[0]) continue;
        int written = snprintf(out + used, out_size - used,
                               "%s【知识卡%u：%s】\n%s",
                               used ? "\n" : "", (unsigned)(i + 1),
                               results[i].topic, results[i].card);
        if (written < 0 || (size_t)written >= out_size - used) {
            out[used] = '\0';
            break;
        }
        used += (size_t)written;
    }
    return used;
}

bool lab_experiment_kb_select(const char *user_text,
                              char *topic_buf,
                              size_t topic_buf_size,
                              char *card_buf,
                              size_t card_buf_size)
{
    if (topic_buf && topic_buf_size > 0) topic_buf[0] = '\0';
    if (card_buf && card_buf_size > 0) card_buf[0] = '\0';
    if (!user_text || !user_text[0] || !card_buf || card_buf_size == 0) return false;

    lab_experiment_kb_result_t best;
    if (lab_experiment_kb_search(user_text, NULL, &best, 1) == 0) return false;
    if (strlen(best.card) >= card_buf_size) return false;

    if (topic_buf && topic_buf_size > 0) {
        snprintf(topic_buf, topic_buf_size, "%s", best.topic);
    }
    snprintf(card_buf, card_buf_size, "%s", best.card);
    return true;
}
