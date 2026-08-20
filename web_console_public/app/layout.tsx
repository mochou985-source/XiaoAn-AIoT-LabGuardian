import type { Metadata } from "next";
import "./globals.css";

export const metadata: Metadata = {
  title: "LabGuardian 远程监管后台",
  description: "LabGuardian ESP32-P4 实验室安全远程监管后台",
  icons: {
    icon: "/favicon.svg",
    shortcut: "/favicon.svg",
  },
};

export default function RootLayout({
  children,
}: Readonly<{
  children: React.ReactNode;
}>) {
  return (
    <html lang="zh-CN">
      <body>{children}</body>
    </html>
  );
}
