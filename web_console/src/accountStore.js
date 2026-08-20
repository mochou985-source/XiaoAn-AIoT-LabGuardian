import { sha256 } from '@noble/hashes/sha2.js';

const STORAGE_KEY = 'labguardian.web.accounts.v2';
const LEGACY_STORAGE_KEY = 'labguardian.web.accounts.v1';
const VERSION = 2;

const cleanText = (value, max = 80) => String(value || '').trim().slice(0, max);
const normalizeFaceName = (value) => cleanText(value, 31).normalize('NFKC').toLocaleLowerCase('zh-CN');

const publicAccount = (account) => ({
  id: account.id,
  name: account.name,
  account: account.account,
  role: account.role,
  group: account.group,
  enabled: account.enabled !== false,
  faceName: account.faceName || '',
  nodeId: account.nodeId || '',
  nodeLabel: account.nodeLabel || '',
  createdAt: account.createdAt,
  updatedAt: account.updatedAt,
  hasPin: Boolean(account.pinHash && account.pinSalt),
});

const validateStoredAccount = (item) => {
  if (!item || typeof item !== 'object') return null;
  if (!['student', 'teacher'].includes(item.role)) return null;
  const name = cleanText(item.name);
  const account = cleanText(item.account, 48);
  if (!name || !account || !item.id) return null;
  const role = item.role;
  const nodeId = role === 'teacher' ? 'FLEET' : cleanText(item.nodeId, 96);
  const nodeLabel = role === 'teacher'
    ? '多节点教师管理端'
    : cleanText(item.nodeLabel, 96);
  return {
    id: cleanText(item.id, 64),
    name,
    account,
    role,
    group: cleanText(item.group, 120),
    enabled: item.enabled !== false,
    faceName: cleanText(item.faceName, 31),
    nodeId,
    nodeLabel,
    pinSalt: cleanText(item.pinSalt, 128),
    pinHash: cleanText(item.pinHash, 128),
    createdAt: item.createdAt || new Date().toISOString(),
    updatedAt: item.updatedAt || item.createdAt || new Date().toISOString(),
  };
};

export function loadAccounts() {
  try {
    const currentRaw = window.localStorage.getItem(STORAGE_KEY);
    const legacyRaw = window.localStorage.getItem(LEGACY_STORAGE_KEY);
    const payload = JSON.parse(currentRaw || legacyRaw || 'null');
    if (!payload || ![1, VERSION].includes(payload.version) || !Array.isArray(payload.accounts)) return [];
    const seen = new Set();
    return payload.accounts.map(validateStoredAccount).filter((item) => {
      if (!item) return false;
      const key = item.account.toLocaleLowerCase('zh-CN');
      if (seen.has(key)) return false;
      seen.add(key);
      return true;
    });
  } catch {
    return [];
  }
}

export function saveAccounts(accounts) {
  window.localStorage.setItem(STORAGE_KEY, JSON.stringify({
    version: VERSION,
    accounts: accounts.map((item) => validateStoredAccount(item)).filter(Boolean),
  }));
}

const bytesToHex = (bytes) => [...bytes].map((byte) => byte.toString(16).padStart(2, '0')).join('');

async function hashPin(pin, salt) {
  const material = new TextEncoder().encode(`${salt}:${pin}`);
  return bytesToHex(sha256(material));
}

export async function createAccount(input, accounts) {
  const name = cleanText(input.name);
  const account = cleanText(input.account, 48);
  const role = input.role === 'teacher' ? 'teacher' : 'student';
  const group = cleanText(input.group, 120);
  const nodeId = role === 'teacher' ? 'FLEET' : cleanText(input.nodeId, 96);
  const nodeLabel = role === 'teacher' ? '多节点教师管理端' : (cleanText(input.nodeLabel, 96) || nodeId);
  const pin = String(input.pin || '');
  if (!name || !account) throw new Error(role === 'teacher' ? '请填写教师姓名和工号' : '请填写学生姓名和学号');
  if (role === 'student' && !nodeId) throw new Error('请先连接当前 P4；学生个人账号必须绑定一个实验节点');
  if (!/^\d{4,12}$/.test(pin)) throw new Error('PIN 需为 4 至 12 位数字');
  if (accounts.some((item) => item.account.toLocaleLowerCase('zh-CN') === account.toLocaleLowerCase('zh-CN'))) {
    throw new Error('该学号或工号已存在');
  }
  const salt = bytesToHex(window.crypto.getRandomValues(new Uint8Array(16)));
  const now = new Date().toISOString();
  const record = {
    id: `ACC-${window.crypto.randomUUID?.() || Date.now().toString(36)}`,
    name, account, role, group, nodeId, nodeLabel,
    enabled: true,
    faceName: '',
    pinSalt: salt,
    pinHash: await hashPin(pin, salt),
    createdAt: now,
    updatedAt: now,
  };
  const next = [...accounts, record];
  saveAccounts(next);
  return { accounts: next, account: publicAccount(record) };
}

export async function verifyAccount(accounts, accountId, pin, nodeId = '') {
  const record = accounts.find((item) => item.id === accountId);
  if (!record || record.enabled === false) throw new Error('账号不存在或已停用');
  if (record.role === 'student' && !nodeId) throw new Error('请先连接学生账号所属的 P4');
  if (record.role === 'student' && !record.nodeId) throw new Error('该旧学生账号尚未绑定 P4，请重新创建账号');
  if (record.role === 'student' && record.nodeId !== nodeId) throw new Error('该学生账号属于另一台 P4，不能切换到当前节点');
  if (!record.pinHash || !record.pinSalt) throw new Error('旧账号尚未设置 PIN，请重新创建');
  if (await hashPin(String(pin || ''), record.pinSalt) !== record.pinHash) throw new Error('PIN 不正确');
  return publicAccount(record);
}

export function bindFace(accounts, accountId, faceName, nodeId) {
  const normalized = normalizeFaceName(faceName);
  if (!normalized) throw new Error('没有可绑定的 P4 人脸身份');
  if (accounts.some((item) => item.id !== accountId && (item.role === 'teacher' || item.nodeId === nodeId) && normalizeFaceName(item.faceName) === normalized)) {
    throw new Error('该 P4 人脸已绑定其他账号');
  }
  let bound = null;
  const now = new Date().toISOString();
  const next = accounts.map((item) => {
    if (item.id !== accountId) return item;
    if (item.role === 'student' && (!nodeId || item.nodeId !== nodeId)) throw new Error('学生人脸只能绑定当前 P4 节点内的账号');
    bound = { ...item, faceName: cleanText(faceName, 31), updatedAt: now };
    return bound;
  });
  if (!bound) throw new Error('请选择需要绑定的账号');
  saveAccounts(next);
  return { accounts: next, account: publicAccount(bound) };
}

export function findAccountByFace(accounts, faceName, nodeId) {
  const normalized = normalizeFaceName(faceName);
  if (!normalized) return null;
  if (!nodeId) return null;
  const record = accounts.find((item) => item.enabled !== false && (item.role === 'teacher' || item.nodeId === nodeId) && normalizeFaceName(item.faceName) === normalized);
  return record ? publicAccount(record) : null;
}

export function setAccountEnabled(accounts, accountId, enabled) {
  const now = new Date().toISOString();
  const next = accounts.map((item) => item.id === accountId ? { ...item, enabled: Boolean(enabled), updatedAt: now } : item);
  saveAccounts(next);
  return next;
}

export function accountToSessionUser(account, method = 'pin') {
  return {
    id: account.id,
    name: account.name,
    account: account.account,
    role: account.role,
    group: account.group || '',
    faceName: account.faceName || '',
    nodeId: account.nodeId || '',
    nodeLabel: account.nodeLabel || account.nodeId || '',
    sessionLevel: method === 'gateway' ? 'server_verified' : method === 'face' ? 'face_presence' : 'local_verified',
    authMethod: method,
    authenticatedAt: new Date().toISOString(),
    controlUntil: method === 'pin' && account.role === 'teacher' ? Date.now() + 5 * 60 * 1000 : 0,
  };
}

export const getPublicAccounts = (accounts) => accounts.map(publicAccount);
