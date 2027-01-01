// As people use it. The version is in package.json.
import { z } from 'zod';
const Order = z.object({ id: z.number().int().positive(), email: z.string().email(), status: z.enum(['open', 'paid', 'sent']), lines: z.array(z.object({ sku: z.string().min(3).max(20), count: z.number().int().min(1), price: z.number() })).min(1), note: z.string().optional(), when: z.union([z.string(), z.number()]) });
const orders = Array.from({ length: 50 }, (_, i) => ({ id: i + 1, email: `u${i}@example.org`, status: ['open', 'paid', 'sent', 'lost'][i % 4], lines: Array.from({ length: i % 4 + 1 }, (_, j) => ({ sku: `sku-${i}-${j}`, count: j + 1, price: i * 1.5 })), when: i % 2 ? '2026-12-31' : i }));
globalThis.kernel = { run: () => orders.reduce((n, o) => { const r = Order.safeParse(o); return n + (r.success ? r.data.lines.length : 1000 + r.error.issues.length); }, 0) };
