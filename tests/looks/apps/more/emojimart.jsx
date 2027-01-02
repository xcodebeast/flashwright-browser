import React from 'react'; import { createRoot } from 'react-dom/client'; const dark = /dark/.test(location.search), root = document.getElementById('root');
import data from '@emoji-mart/data'; import Picker from '@emoji-mart/react';
createRoot(root).render(<div style={{ padding: 24, display: 'flex', gap: 24 }}><Picker data={data} theme={dark ? 'dark' : 'light'} set="native" maxFrequentRows={0}/><Picker data={data} theme="dark" set="native" perLine={7} emojiButtonColors={['rgba(155,223,88,.7)']} maxFrequentRows={0} previewPosition="none"/></div>);
