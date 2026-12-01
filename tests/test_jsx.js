globalThis.JSX = (tag, attrs, children) => [tag, attrs, children];
const Box = "component";
const attrs = { enabled: true };
function render(JSX) {
    return <Box {attrs} data-id="v"><kid/>{7} hello</Box>;
}
const expected = '["component",{"enabled":true,"data-id":"v"},[["kid",{},[]],7," hello"]]';
if (JSON.stringify(render(null)) !== expected)
    throw Error("JSX did not preserve tags, attributes, children or factory scope");
