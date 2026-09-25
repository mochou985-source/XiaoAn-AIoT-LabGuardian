import type { Metadata } from "next";
import "./globals.css";

export const metadata: Metadata = {
  title: "小安实验智护 · 安全监管工作台",
  description: "实验室安全监测、MaixCAM Pro视觉状态、事件确认及实验指导工作台。",
  icons: { icon: "/favicon.svg", shortcut: "/favicon.svg" },
};
export default function RootLayout({ children }: Readonly<{ children: React.ReactNode }>) {
  return <html lang="zh-CN"><body>{children}</body></html>;
}
