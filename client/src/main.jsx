import React from 'react';
import ReactDOM from 'react-dom/client';
import App from './App.jsx';
import './styles.css';

// Native (Go + WebView2) shell uses a standard window frame: no title-bar overlay to reserve space for
if (new URLSearchParams(window.location.search).get('shell') === 'native') {
  document.body.classList.add('native-frame');
}

ReactDOM.createRoot(document.getElementById('root')).render(
  <React.StrictMode>
    <App />
  </React.StrictMode>
);
