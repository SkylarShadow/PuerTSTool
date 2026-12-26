"use strict";
// 每个 VM 独立运行一份，通过 Bridge 与 C++ 通信，避免直接持有 GameInstance
const { blueprint, argv } = require("puerts");
const bridge = argv.getByName("Bridge");
const records = new Map();
const entries = new WeakSet();
let retired = false, slot = -1;
// 定时器队列只保留 ID，取消时即可释放业务回调和参数
const timers = new Map();
const cancel = globalThis.clearTimeout;
function dispatchTimer(id) {
    const item = timers.get(id);
    if (!item || retired) return;
    if (!item.repeat) timers.delete(id);
    const {fn, args} = item;
    fn(...args);
}
function timerCallback(id) {
    return () => dispatchTimer(id.value);
}
function schedule(start, repeat) {
    return (fn, delay, ...args) => {
        if (retired) return;
        if (typeof fn !== "function") throw TypeError("Invalid timer callback");
        const key = {};
        const id = start(timerCallback(key), delay);
        timers.set(id, {fn, args, repeat});
        key.value = id;
        return id;
    };
}

if (cancel && globalThis.setTimeout && globalThis.setInterval) {
    globalThis.setTimeout = schedule(globalThis.setTimeout, false);
    globalThis.setInterval = schedule(globalThis.setInterval, true);
    globalThis.clearTimeout = globalThis.clearInterval = id => {
        timers.delete(id);

        cancel(id);
    };
}
// 按 C++ 约定的字段顺序解析蓝图绑定信息
const read = payload => {
    const [id, moduleId, name, ...methods] = payload.split("\n");
    return {id, moduleId, name, methods: methods.filter(Boolean)};
};
function implementation(spec) {
    const type = require(spec.moduleId, true)[spec.name];
    if (typeof type !== "function") throw Error("Missing export " + spec.name);
    const proto = type.prototype;
    for (const method of spec.methods) {
        if (typeof proto[method] !== "function") throw Error("Missing method " + method);
    }
    return proto;
}
// 先检查对象归属，首次调用时再加载并缓存业务实现
function entry(record, method) {
    return function() {
        if (retired || !record.active || !bridge.Owns(this)) return;
        const version = record.current;
        if (!version.proto) {
            if (version.loading) throw Error("Recursive module initialization " + version.id);
            version.loading = true;
            try { version.proto = implementation(version); }
            finally { version.loading = false; }
        }
        return Reflect.apply(version.proto[method], this, arguments);
    };
}
// 蓝图加载时先混入代理方法,让模块保持lazy load
function install(cls, spec) {
    if (records.has(spec.id)) throw Error("Duplicate binding " + spec.id);
    const record = {active:true, current:spec};
    class Hook {}
    for (const key of spec.methods) {
        const fn=entry(record,key);
        entries.add(fn);
        Object.defineProperty(Hook.prototype, key, {value:fn, configurable:true});
    }
    const target = blueprint.tojs(cls);
    blueprint.mixin(target, Hook, {objectTakeByNative:true, noMixinedWarning:slot>0});
    records.set(spec.id, record);
    // 蓝图重编译后可能复用旧原型，需要替换残留的辅助方法
    for (const key of spec.methods) {
        const desc = Object.getOwnPropertyDescriptor(target.prototype,key);
        if (entries.has(desc?.value)) Object.defineProperty(target.prototype,key,
            Object.getOwnPropertyDescriptor(Hook.prototype,key));
    }
}
function command(op, cls, payload) {
    switch (op) {
        case "init":
            slot=Number(payload);
            console.log("[PuerTSTool] initialized VM "+slot);
            break;
        case "retire":
            // 单个 PIE 实例退出时，清理当前 VM 的定时器和业务引用
            retired=true;
            for (const id of timers.keys()) cancel(id);
            timers.clear();

            for (const record of records.values()) record.current.proto=undefined;
            break;
        case "install": install(cls,read(payload)); break;
        case "drop":
        case "remove": {
            const record=records.get(payload);
            if (record) {
                if (op==="remove") {
                    const target=blueprint.tojs(cls);
                    blueprint.unmixin(target);
                    for (const key of record.current.methods) {
                        const desc=Object.getOwnPropertyDescriptor(target.prototype,key);
                        if (desc?.configurable && entries.has(desc.value)) delete target.prototype[key];
                    }
                }
                record.active=false;
                record.current.proto=undefined;
                records.delete(payload);
            }
            break;
        }
        case "stage": {
            // 热重载时只预检已加载的模块，等待各 VM 确认后再切换
            const spec=read(payload), record=records.get(spec.id);
            if (!record) throw Error("Binding not installed " + spec.id);
            if (!retired && record.current.proto) spec.proto=implementation(spec);
            record.pending=spec;
            break;
        }
        case "commit":
            for (const record of records.values()) if (record.pending) {
                record.previous=record.current;
                record.current=record.pending;
            }
            break;
        case "abort":
        case "finish":
            // 失败时恢复旧版本，成功时只清理临时引用。
            for (const record of records.values()) {
                if (op==="abort" && record.previous) record.current=record.previous;
                record.pending=record.previous=undefined;
            }
            break;
        default: throw Error("Unexpected operation " + op);
    }
}
bridge.Control.Bind((op,cls,payload)=>{
    try { command(op,cls,payload); bridge.Acknowledge(true); }
    catch (error) {
        console.error("[PuerTSTool] VM "+slot+" "+op+" "+(error.stack || error));
        bridge.Acknowledge(false);
    }
});
exports.__auto_release=false;

