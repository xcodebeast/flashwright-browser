// As people use it. The version is in package.json.
import { createElement as h } from 'react'; import { renderToString } from 'react-dom/server.browser';
const Row = ({ item, chosen }) => h('tr', { className: chosen ? 'chosen' : undefined, 'data-id': item.id }, h('td', null, item.id), h('td', { style: { color: item.id % 2 ? 'red' : 'blue' } }, item.name), h('td', null, h('button', { onClick() {} }, 'Pick ' + item.id))), items = Array.from({ length: 50 }, (_, i) => ({ id: i, name: `Item <${i}>` }));
globalThis.kernel = { run: () => renderToString(h('table', null, h('tbody', null, items.map(i => h(Row, { key: i.id, item: i, chosen: i.id === 7 }))))).length };
