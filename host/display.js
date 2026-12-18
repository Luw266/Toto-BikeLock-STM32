'use strict';

// 控制台预览和服务端使用相同的点阵字宽、分行规则和字节上限。
function displayLayout(text, widths) {
  if (typeof text !== 'string' || /["\\]/.test(text)) throw Error('请使用中文引号，避免反斜线');
  if (new TextEncoder().encode(text).length > 79) throw Error('超过 79 字节，请缩短到约 26 个汉字');
  const rows = [''];
  let width = 0;
  for (const ch of text) {
    if (!widths[ch]) throw Error('字库不支持「' + ch + '」，请换个字');
    if (width + widths[ch] > 258) {
      if (rows.length === 2) throw Error('超出屏幕两行，请缩短文字');
      rows.push('');
      width = 0;
    }
    rows[rows.length - 1] += ch;
    width += widths[ch];
  }
  return rows.join('\n');
}

function displayPacket(data, widths) {
  const {content_id, text, text2, text3, interval_s = 5} = data;
  if (typeof content_id !== 'string' || !/^[a-zA-Z0-9_-]{1,31}$/.test(content_id)) throw Error('公告编号无效');
  if (!Number.isInteger(interval_s) || interval_s < 3 || interval_s > 60) throw Error('间隔应为 3 到 60 秒的整数');
  if ((text2 !== undefined && (!text || !text2)) || (text3 !== undefined && (!text2 || !text3))) {
    throw Error('请依次填写公告');
  }
  const items = [text];
  if (text2 !== undefined) items.push(text2);
  if (text3 !== undefined) items.push(text3);
  for (const item of items) displayLayout(item, widths);
  return {content_id, text, text2, text3, interval_s};
}

if (typeof module !== 'undefined') module.exports = {displayPacket, displayLayout};
