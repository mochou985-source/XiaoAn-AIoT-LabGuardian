const sensors = [
  ["温度", "25.8", "C", "正常"],
  ["湿度", "58", "%", "稳定"],
  ["CO2", "612", "ppm", "正常"],
  ["TVOC", "128", "ppb", "正常"],
  ["烟雾", "36", "ADC", "低"],
  ["门禁", "关闭", "", "受控"],
];

const events = [
  ["09:12", "门禁", "通过", "张三完成人脸验证，门禁放行。"],
  ["10:26", "巡检", "正常", "P4 摄像头完成实验台抓拍，未发现明火或烟雾。"],
  ["11:04", "风险", "观察", "CO2 较基线上升，已建议通风并继续观察。"],
  ["13:38", "日报", "已生成", "安全日报写入本地后台，等待人工确认闭环。"],
  ["15:20", "处置", "已闭环", "管理员确认现场安全，事件归档。"],
];

const evidence = [
  ["传感器硬规则", "18%"],
  ["自适应基线", "31%"],
  ["K230/视觉巡检", "22%"],
  ["D-S 融合输出", "28%"],
];

const commandCards = [
  ["开始巡检", "触发 P4 抓拍与本地风险刷新", "primary"],
  ["生成日报", "汇总今日事件、指标和闭环状态", "purple"],
  ["应急处置", "控制门禁、风扇、蜂鸣器", "danger"],
  ["刷新风险", "重新计算证据融合风险指数", "warning"],
];

export default function Home() {
  return (
    <main className="shell">
      <aside className="sidebar">
        <div className="brand">
          <div className="brandMark">LG</div>
          <div>
            <strong>LabGuardian</strong>
            <span>ESP32-P4 实验室中控</span>
          </div>
        </div>
        <nav className="nav">
          <a className="active">总览</a>
          <a>智能巡检</a>
          <a>风险大脑</a>
          <a>安全日报</a>
          <a>处置中心</a>
        </nav>
        <div className="scanCard">
          <div className="qrIcon">▦</div>
          <b>局域网扫码访问</b>
          <span>优先扫描 P4 屏幕二维码。P4 换网后，二维码会显示新的局域网地址。</span>
        </div>
      </aside>

      <section className="content">
        <header className="topbar">
          <div>
            <p className="eyebrow">Local Lab Safety Dashboard</p>
            <h1>实验室安全监管后台</h1>
          </div>
          <div className="topActions">
            <span className="statusDot">● P4 在线</span>
            <span className="date">LabGuardian Console</span>
          </div>
        </header>

        <section className="heroGrid">
          <div className="heroCard">
            <div className="heroCopy">
              <p className="eyebrow">Live Command Center</p>
              <h2>P4 主控、K230 边缘视觉、云端视觉复核的实验室安全闭环</h2>
              <p>
                P4 负责传感器融合、门禁控制、风险计算和事件闭环；K230 后续负责本地 YOLO 巡检；
                只有异常或低置信度画面上传云端视觉复核，避免把系统做成单纯摄像头说明书。
              </p>
            </div>
            <div className="heroStats">
              <div><strong>12</strong><span>今日巡检</span></div>
              <div><strong>2</strong><span>待复核事件</span></div>
              <div><strong>5</strong><span>门禁记录</span></div>
            </div>
          </div>

          <section className="panel riskPanel">
            <div className="panelHead">
              <div>
                <p className="eyebrow">Risk Brain</p>
                <h2>融合风险指数</h2>
              </div>
              <span className="pill ok">低风险</span>
            </div>
            <div className="gaugeWrap">
              <div className="gauge">
                <div className="gaugeCore">
                  <strong>28%</strong>
                  <span>综合风险</span>
                </div>
              </div>
              <div className="riskBreakdown">
                {evidence.map(([label, value]) => (
                  <div key={label}><span>{label}</span><b>{value}</b></div>
                ))}
              </div>
            </div>
          </section>
        </section>

        <section className="grid two">
          <section className="panel">
            <div className="panelHead">
              <div>
                <p className="eyebrow">Sensors</p>
                <h2>实时环境参数</h2>
              </div>
              <span className="pill ok">受控</span>
            </div>
            <div className="metricsGrid">
              {sensors.map(([label, value, unit, state]) => (
                <div className="metricCard" key={label}>
                  <div className="metricIcon">{label.slice(0, 1)}</div>
                  <div>
                    <div className="metricLabel">{label}</div>
                    <div className="metricValue">{value}<span>{unit}</span></div>
                  </div>
                  <span className="metricState">{state}</span>
                </div>
              ))}
            </div>
          </section>

          <section className="panel">
            <div className="panelHead">
              <div>
                <p className="eyebrow">Inspection</p>
                <h2>巡检与处置状态</h2>
              </div>
              <span className="pill warn">1 项待确认</span>
            </div>
            <div className="patrolList">
              <div><b>P4 摄像头</b><span>实时预览与快照抓取</span><strong>在线</strong></div>
              <div><b>K230 YOLO</b><span>后续接入本地巡检模型</span><strong>待接入</strong></div>
              <div><b>云端视觉</b><span>仅复核异常或低置信度画面</span><strong>可用</strong></div>
              <div><b>事件闭环</b><span>人工确认后写入日报和后台</span><strong>待确认</strong></div>
            </div>
          </section>
        </section>

        <section className="grid bottom" style={{ marginTop: 20 }}>
          <section className="panel">
            <div className="panelHead">
              <div>
                <p className="eyebrow">Actions</p>
                <h2>远程控制</h2>
              </div>
            </div>
            <div className="commandGrid">
              {commandCards.map(([title, text, tone]) => (
                <button className={`commandCard ${tone}`} key={title}>
                  <strong>{title}</strong>
                  <span>{text}</span>
                </button>
              ))}
            </div>
          </section>

          <section className="panel">
            <div className="panelHead">
              <div>
                <p className="eyebrow">Daily Briefing</p>
                <h2>今日安全日报</h2>
              </div>
              <span className="pill warn">待确认闭环</span>
            </div>
            <div className="eventList">
              {events.map(([time, type, state, text]) => (
                <div className="event" key={`${time}-${type}`}>
                  <time>{time}</time>
                  <span className="tag">{type}</span>
                  <strong>{state}</strong>
                  <p>{text}</p>
                </div>
              ))}
            </div>
          </section>
        </section>
      </section>
    </main>
  );
}
