import React, {useEffect, useState} from 'react';

export default function App() {
  const [state, set] = useState({});
  const [code, edit] = useState('');
  const send = value => window.webkit.messageHandlers.member.postMessage(value);
  useEffect(() => {
    window.receive = set;
    send('status');
    return () => { delete window.receive; };
  }, []);
  return <main>
    <header>OrbNet <small>MAC &middot; INTERNAL</small></header>
    <h1>{state.vip || (state.joined ? 'Waiting for a virtual IP' : 'Join a network')}</h1>
    <p>{state.adapter || 'Starting member...'} &middot; Routes {state.routes ?? 0} / {state.expected ?? 0}</p>
    <strong>{state.error}</strong>
    {!state.joined && <form onSubmit={e => {
      e.preventDefault();
      send('join ' + code.trim());
      edit('');
    }}>
      <input type="password" autoComplete="off" placeholder="Invitation code" value={code}
        onChange={e => edit(e.target.value)} />
      <button disabled={!code.trim()}>Join</button>
    </form>}
    {state.members?.map((m,i) => <article key={i}>
      <b>{m.name}</b><span>{m.vip}</span>
      <small>{m.vip===state.vip ? 'This Mac' : ['Offline','LAN','Direct','Relay','Direct (path unconfirmed)'][m.mode]}</small>
    </article>)}
    {state.joined && <button onClick={()=> send('leave')}>Leave network</button>}
  </main>;
}
