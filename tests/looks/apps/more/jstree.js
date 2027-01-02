const jQuery = require('jstree/node_modules/jquery'); require('jstree'); {
  document.getElementById('root').innerHTML = '<div style="font:14px sans-serif;padding:20px;display:grid;grid-template-columns:1fr 1fr;gap:20px"><div id=a></div><div id=b></div></div>';
  const data = [{ text: 'Documents', state: { opened: true }, children: [{ text: 'Invoices', state: { opened: true }, children: [{ text: '2025.pdf', icon: 'jstree-file' }, { text: '2026.pdf', icon: 'jstree-file', state: { selected: true } }] }, { text: 'Letters', children: [{ text: 'x' }] }] }, { text: 'Pictures', state: { opened: true }, children: [{ text: 'Summer', children: [{ text: 'y' }] }, { text: 'cover.png', icon: 'jstree-file', state: { disabled: true } }] }, { text: 'Trash' }];
  jQuery('#a').jstree({ core: { data, animation: 0 } }); jQuery('#b').jstree({ core: { data, animation: 0, themes: { dots: false } }, plugins: ['checkbox', 'wholerow'] });
} import 'jstree/dist/themes/default/style.css';
