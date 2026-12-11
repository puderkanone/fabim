// Gemeinsame Teile für die Telegram-Mitteilungen.
// Der Bot-Schlüssel liegt nur als GitHub-Geheimnis TELEGRAM_TOKEN vor, nie im Code.
// Die Abos (welcher Chat was bekommen will) liegen verschlüsselt in scripts/abos.enc.
// Schlüssel dafür ist der Bot-Schlüssel, ohne ihn ist die Datei im öffentlichen Projekt unlesbar.
import { createCipheriv, createDecipheriv, createHash, randomBytes } from 'node:crypto';
import fs from 'node:fs';

export const TOKEN = process.env.TELEGRAM_TOKEN ?? '';
export const PAGE = 'https://puderkanone.github.io/fabim/';
const FILE = new URL('./abos.enc', import.meta.url);
const RAW = 'https://raw.githubusercontent.com/puderkanone/fabim/main/scripts/abos.enc';
const key = () => createHash('sha256').update('abos:' + TOKEN).digest();

const empty = () => ({ offset:0, chats:{} });
function decrypt(text) {
  const buf = Buffer.from(text.trim(), 'base64');
  const decipher = createDecipheriv('aes-256-gcm', key(), buf.subarray(0, 12));
  decipher.setAuthTag(buf.subarray(12, 28));
  return JSON.parse(Buffer.concat([decipher.update(buf.subarray(28)), decipher.final()]).toString('utf8'));
}
export function loadAbos() {
  try { return decrypt(fs.readFileSync(FILE, 'utf8')); } catch { return empty(); }
}
// Neuester Stand direkt aus dem Projekt, für lange Läufe (neue Abos gelten dann ohne Neustart).
export async function freshAbos() {
  try { const res = await fetch(`${RAW}?t=${Date.now()}`); return res.ok ? decrypt(await res.text()) : loadAbos(); } catch { return loadAbos(); }
}
export function saveAbos(state) {
  const iv = randomBytes(12), cipher = createCipheriv('aes-256-gcm', key(), iv);
  const data = Buffer.concat([cipher.update(JSON.stringify(state), 'utf8'), cipher.final()]);
  fs.writeFileSync(FILE, Buffer.concat([iv, cipher.getAuthTag(), data]).toString('base64') + '\n');
}

export async function tg(method, body) {
  const res = await fetch(`https://api.telegram.org/bot${TOKEN}/${method}`, {
    method:'POST', headers:{ 'Content-Type':'application/json' }, body:JSON.stringify(body)
  });
  const json = await res.json().catch(() => ({}));
  if (!json.ok) console.log(`Telegram ${method}: ${json.description ?? res.status}`);
  return json;
}
export const html = s => String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');

// Schickt eine Nachricht an alle Chats, auf die want(abo) zutrifft.
export async function sendTo(abos, want, text, probe = false) {
  const chats = Object.entries(abos.chats).filter(([, abo]) => want(abo));
  console.log(`--- an ${chats.length} Chat(s):\n${text}\n`);
  if (probe || !TOKEN) return;
  for (const [chat] of chats) await tg('sendMessage', { chat_id:chat, text, parse_mode:'HTML', link_preview_options:{ is_disabled:true } });
}
