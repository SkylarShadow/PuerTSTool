"use strict";
// 构建入口，编译TS 并生成供UE 读取的蓝图绑定清单
const fs=require("node:fs"), path=require("node:path");
const {createHash}=require("node:crypto");
const project=path.resolve(process.argv[2] || ".");
const ts=require(require.resolve("typescript",{paths:[project]}));
const root=path.resolve(project,process.argv[3]?.startsWith("--") ? "TypeScript" : process.argv[3] || "TypeScript");
const candidate=process.argv.includes("--candidate");
const output=path.join(project,"Content/JavaScript/PuerTSTool");
const boot=fs.readFileSync(path.join(__dirname,"boot.js"));
const hash=createHash("sha256").update(boot);
const rows=[], files=new Map(), ids=new Set();
const has=(n,k)=>n.modifiers?.some(m=>m.kind===k);
const exported=n=>has(n,ts.SyntaxKind.ExportKeyword);
// 从AST语法树中匹配蓝图接口和同名导出类
function inspect(file,mod) {
    const source=ts.createSourceFile(file,fs.readFileSync(file,"utf8"),ts.ScriptTarget.Latest,true);
    const fail=msg=>{throw Error(file+": "+msg)};
    for (const it of source.statements.filter(ts.isInterfaceDeclaration)) {
        if (!exported(it)) continue;
        const name=it.name.text;
        const base=it.heritageClauses?.[0]?.types[0]?.expression.getText(source);
        if (!base?.startsWith("UE.") || !base.endsWith("_C")) continue;
        const parts=base.split(".").slice(1), type=parts.pop(), asset=parts.at(-1);
        if (parts.length<2 || type!==asset+"_C") fail("Invalid blueprint type "+base);
        const cls=source.statements.find(n=>ts.isClassDeclaration(n)&&exported(n)&&n.name?.text===name);
        if (!cls || has(cls,ts.SyntaxKind.DefaultKeyword)) fail("Expected named export class "+name);
        if (ts.getDecorators(cls)?.length || cls.heritageClauses?.some(h=>h.token===ts.SyntaxKind.ExtendsKeyword))
            fail("Remove legacy decorators and JS inheritance");
        const id="/"+parts.join("/")+"."+type;
        if (ids.has(id.toLowerCase())) fail("Duplicate binding "+id);
        ids.add(id.toLowerCase());
        // 记录实例方法、必需参数数量和签名，供绑定校验和热重载使用
        const methods=[];
        for (const member of cls.members) {
            if (has(member,ts.SyntaxKind.StaticKeyword)) continue;
            if (ts.isPropertyDeclaration(member) && !member.initializer && !ts.isPrivateIdentifier(member.name)) continue;
            if (!ts.isMethodDeclaration(member) || !ts.isIdentifier(member.name) ||
                ["constructor","__proto__","StaticClass"].includes(member.name.text))
                fail("Use prototype methods and uninitialized fields only");
            if (member.body) {
                const method=member.name.text;
                if (methods.some(m=>m.name.toLowerCase()===method.toLowerCase()))
                    fail("Duplicate method "+method);
                const required=member.parameters.filter(p=>!p.questionToken && !p.initializer && !p.dotDotDotToken && p.name.getText(source)!=="this").length;
                const signature=member.parameters.map(p=>p.getText(source)).join(",")+"->"+(member.type?.getText(source)||"");
                methods.push({name:method,required,signature});
            }
        }
        rows.push({id,mod,name,methods:methods.sort((a,b)=>a.name.localeCompare(b.name))});
    }
    // 编译为 CommonJS，并内嵌源码映射，方便调试 TS。
    const result=ts.transpileModule(source.text,{fileName:file,reportDiagnostics:true,compilerOptions:{
        module:ts.ModuleKind.CommonJS,target:ts.ScriptTarget.ES2022,useDefineForClassFields:false,
        inlineSources:true,inlineSourceMap:true,sourceRoot:path.dirname(file).replaceAll("\\","/")+"/"
    }});
    if(result.diagnostics?.length) fail(result.diagnostics.map(d=>ts.flattenDiagnosticMessageText(d.messageText," ")).join("\n"));
    files.set(mod,result.outputText);
    hash.update(mod).update("\0").update(result.outputText).update("\0");
}
function walk(dir){
    for (const item of fs.readdirSync(dir,{withFileTypes:true}).sort((a,b)=>a.name.localeCompare(b.name))) {
        const file=path.join(dir,item.name);
        if (item.isDirectory() && item.name!=="node_modules") walk(file);
        if (item.isFile() && /(?<!\.d)\.ts$/i.test(item.name))
            inspect(file,path.relative(root,file).replaceAll("\\","/").replace(/\.ts$/i,".js"));
    }
}
// 指定 --check 时先按项目 tsconfig.json 做完整类型检查。
if (process.argv.includes("--check")) {
    const config=path.join(project,"tsconfig.json");
    const parsed=ts.getParsedCommandLineOfConfigFile(config,{noEmit:true},{
        ...ts.sys,onUnRecoverableConfigFileDiagnostic:d=>{throw Error(ts.flattenDiagnosticMessageText(d.messageText," "))}});
    const errors=[...parsed.errors,...ts.getPreEmitDiagnostics(ts.createProgram(parsed.fileNames,parsed.options))];
    if(errors.length) throw Error(ts.formatDiagnostics(errors,{
        getCurrentDirectory:()=>project,getCanonicalFileName:n=>n,getNewLine:()=>"\n"}));
}
walk(root);
hash.update(JSON.stringify(rows));
// 根据启动脚本、编译产物和绑定信息生成版本目录名
const version=hash.digest("hex").slice(0,24);
const pieces=[];
function uint(n){const b=Buffer.alloc(4); b.writeUInt32LE(n);pieces.push(b)}
function str(s){const b=Buffer.from(s);if(!b.length||b.length>16384)throw Error("Bad field");uint(b.length);pieces.push(b)}
// 写入 PTS2 文件头，先为总字节数留位，组装完成后回填
uint(0x32535450);uint(0);str(version);uint(rows.length);
for(const row of rows) {
    str(row.id);str("PuerTSTool/"+version+"/"+row.mod);str(row.name);
    uint(row.methods.length);for (const method of row.methods) {
        str(method.name);uint(method.required);
        str(createHash("sha256").update(method.signature).digest("hex").slice(0,16));
    }
}
const bytes=Buffer.concat(pieces);bytes.writeUInt32LE(bytes.length,4);
function publish(file,data){
    fs.mkdirSync(path.dirname(file),{recursive:true});
    if(fs.existsSync(file)&&fs.readFileSync(file).equals(Buffer.from(data)))return;
    const tmp=file+"."+process.pid+".tmp";
    fs.writeFileSync(tmp,data);fs.renameSync(tmp,file);
}
// 先写业务 JS，最后发布清单,热重载只生成候选清单，等待 UE 确认
for(const [mod,js] of files) publish(path.join(output,version,mod),js);
if(!candidate) publish(path.join(output,"boot.js"),boot);
publish(path.join(project,"Intermediate/PuerTSTool/bindings.json"),JSON.stringify({version,rows},null,2));
publish(candidate ? path.join(project,"Intermediate/PuerTSTool/candidate.bin") : path.join(output,"bindings.bin"),bytes);
console.log("PuerTSTool "+version+" bindings="+rows.length);


