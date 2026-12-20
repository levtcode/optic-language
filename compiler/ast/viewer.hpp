#pragma once

#include <string_view>

namespace optic::compiler::ast {
inline constexpr std::string_view viewer_header = R"HTML(<!doctype html>
<html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Optic · Syntax tree</title>
<style>
*{box-sizing:border-box}
body{margin:0;color:#dce7f3;background:#101722;font:14px system-ui}
header,nav,h2{display:flex;align-items:center;gap:10px;padding:14px 20px;margin:0;
border-bottom:1px solid #2b384a}
header{background:#161f2e}strong{font-size:18px;color:#72e4d7}
select,input,button{background:#1b2739;color:inherit;border:1px solid #394962;
border-radius:6px;padding:7px 10px;font:inherit;min-width:0}
select{max-width:60%;margin-left:auto}button,select{cursor:pointer}
button:hover,summary:hover,.leaf:hover{background:#283955}
nav{flex-wrap:wrap}input{flex:1}output{color:#a7bad1;font-size:12px}
main{display:grid;grid-template-columns:55% 45%;height:calc(100dvh - 128px)}
section{min-width:0;display:flex;flex-direction:column;border-right:1px solid #2b384a}
h2{font-size:12px;letter-spacing:.08em;text-transform:uppercase;color:#9eb0ca}
#tree,pre{overflow:auto;flex:1;padding:18px;margin:0;font:14px/1.8 ui-monospace,monospace}
#tree{white-space:nowrap}details>div{border-left:1px solid #384961;margin-left:.55em;padding-left:1.1em}
summary,.leaf{cursor:pointer;padding:1px 6px;border-radius:4px;width:max-content;color:#8cdad4}
.leaf{padding-left:1.5em}summary::marker{color:#8295af}
small{color:#a4b4c9;margin:0 .6em}.Literal{color:#97dda6}.Name,.Qualified,.Member{color:#f6cb82}
.Function,.Variable,.Class,.Struct{color:#c8abff}.Binary,.Unary,.Assign{color:#f79fae}
.active{background:#293e59;outline:1px solid #547da3}
mark{background:#365571;color:white;border-radius:3px}
#info{padding:14px 20px;border-bottom:1px solid #2b384a;overflow-wrap:anywhere;max-height:30%;overflow:auto}
pre{tab-size:4;color:#bfccdc}
@media(max-width:720px){main{grid-template-columns:100%;height:auto}section{height:45dvh}header,nav{padding:10px}}
</style>
<header><strong>Optic</strong>Syntax tree<select id="files" aria-label="Module"></select></header>
<nav><input id="query" type="search" placeholder="Find a node" aria-label="Find a node">
<output id="count"></output><button id="next">Next</button><button id="expand">Expand all</button>
<button id="collapse">Collapse all</button><button id="less" aria-label="Zoom out">−</button>
<button id="more" aria-label="Zoom in">+</button></nav>
<main><section><h2>Tree</h2><div id="tree"></div></section>
<section><h2>Source</h2><div id="info"></div><pre id="source"></pre></section></main>
<script type="application/json" id="data">)HTML";

inline constexpr std::string_view viewer_footer = R"HTML(</script>
<script>
const byId = id => document.getElementById(id);
const {modules} = JSON.parse(byId('data').textContent);
const files = byId('files'), tree = byId('tree'), source = byId('source');
const query = byId('query'), count = byId('count');
const decoder = new TextDecoder();
let bytes, rows, active, matches = [], index = 0, size = 14;

function select(row, node) {
    active?.classList.remove('active');
    active = row;
    row.classList.add('active');
    const {line, column, begin, end} = node.span;
    byId('info').textContent = node.label + ' · ' + line + ':' + column +
        ' · bytes ' + begin + '–' + end + ' · ' + node.children.length +
        (node.children.length === 1 ? ' child' : ' children');
    const mark = document.createElement('mark');
    mark.textContent = decoder.decode(bytes.subarray(begin, end));
    source.replaceChildren(decoder.decode(bytes.subarray(0, begin)), mark,
                           decoder.decode(bytes.subarray(end)));
    source.scrollTop = mark.offsetTop - source.offsetTop - 48;
    source.scrollLeft = Math.max(0, mark.offsetLeft - source.offsetLeft - 32);
}

function branch(node) {
    const group = node.children.length > 0;
    const row = document.createElement(group ? 'summary' : 'div');
    if (!group) {
        row.tabIndex = 0;
        row.onkeydown = event => { if (event.key === 'Enter') row.click(); };
    }
    row.className = (group ? '' : 'leaf ') + node.kind;
    const role = document.createElement('small'), location = document.createElement('small');
    role.textContent = node.role;
    location.textContent = node.span.line + ':' + node.span.column;
    if (node.role) row.append(role);
    row.append(node.label, location);
    row.onclick = () => select(row, node);
    rows.push({row, node});
    if (!group) return row;
    const details = document.createElement('details'), children = document.createElement('div');
    details.open = true;
    for (const child of node.children) children.append(branch(child));
    details.append(row, children);
    return details;
}

function load() {
    const module = modules[files.selectedIndex];
    if (!module) {
        tree.textContent = 'No modules parsed successfully.';
        return;
    }
    bytes = new TextEncoder().encode(module.source);
    rows = [];
    tree.replaceChildren(branch(module.root));
    query.value = '';
    matches = [];
    count.textContent = rows.length + ' nodes';
    select(rows[0].row, module.root);
}
function findNext() {
    if (!matches.length) return;
    const {row, node} = matches[index];
    for (let p = row.parentElement; p; p = p.parentElement) {
        if (p.tagName === 'DETAILS') p.open = true;
    }
    select(row, node);
    row.scrollIntoView({block:'nearest'});
    count.textContent = (index + 1) + ' / ' + matches.length;
    index = (index + 1) % matches.length;
}
query.oninput = () => {
    const term = query.value.toLowerCase();
    matches = term ? (rows || []).filter(({node}) => node.label.toLowerCase().includes(term)) : [];
    index = 0;
    count.textContent = term ? '0 matches' : (rows || []).length + ' nodes';
    findNext();
};
query.onkeydown = event => { if (event.key === 'Enter') findNext(); };
byId('next').onclick = findNext;
for (const action of ['expand', 'collapse']) {
    byId(action).onclick = () => {
        for (const group of tree.querySelectorAll('details')) group.open = action === 'expand';
    };
}
function zoom(delta) {
    size = Math.min(28, Math.max(10, size + delta));
    tree.style.fontSize = source.style.fontSize = size + 'px';
}
byId('more').onclick = () => zoom(2);
byId('less').onclick = () => zoom(-2);
for (const module of modules) files.add(new Option(module.path));
files.onchange = load;
load();
</script></html>
)HTML";
} // namespace optic::compiler::ast
