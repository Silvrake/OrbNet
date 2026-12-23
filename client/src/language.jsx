import React from 'react';
import en from './en.json';

const key = 'orbnet.language';
const options = ['auto', 'zh', 'en'];
const initial = window.orbnetLanguage || new URLSearchParams(location.search).get('lang') || localStorage.getItem(key);
const preference = options.includes(initial) ? initial : 'auto';
const english = preference === 'auto' ? !navigator.language.toLowerCase().startsWith('zh') : preference === 'en';
document.documentElement.lang = english ? 'en' : 'zh-CN';

export function uiText(text) {
  if (!english || !/[一-鿿]/.test(text)) return text;
  if (Object.prototype.hasOwnProperty.call(en, text)) return en[text];
  return text.replace(/[一-鿿]+/g, part => en[part] ?? part)
    .replaceAll('，', ', ').replaceAll('。', '. ').replaceAll('：', ': ')
    .replaceAll('（', ' (').replaceAll('）', ')').replaceAll('、', ', ').replaceAll('？', '?');
}

export function LanguagePicker() {
  async function change(event) {
    const value = event.target.value;
    if (!options.includes(value)) return;
    localStorage.setItem(key, value);
    if (window.webkit?.messageHandlers?.language) {
      window.webkit.messageHandlers.language.postMessage(value);
      return;
    }
    if (new URLSearchParams(location.search).get('shell') === 'native') {
      try {
        await fetch('/native/language', { method: 'POST', body: value });
      } catch { /* The browser still keeps the preference. */ }
    }
    const next = new URL(location.href);
    next.searchParams.set('lang', value);
    location.replace(next.href);
  }
  return <label className="language-picker">
    {english ? 'Language' : '语言'}
    <select defaultValue={preference} onChange={change}>
      <option value="auto">{english ? 'System' : '跟随系统'}</option>
      <option value="zh">简体中文</option>
      <option value="en">English</option>
    </select>
  </label>;
}
