import * as UE from "ue";

/** Resolve on demand. Do not cache World or GameInstance across PIE or travel. */
export function subsystem(context: UE.Object) {
    return UE.TSSubsystem.Get(context);
}

/** Invoke immediately before creating a component or widget from a freshly loaded class. */
export function ensureBound(target: UE.Class): void {
    if (!UE.TSSubsystem.EnsureBound(target)) {
        throw new Error("Cannot install TypeScript bindings for " + target.GetName());
    }
}

export function log(scope: string, ...values: unknown[]): void {
    console.log("[" + scope + "] " + values.map(String).join(" "));
}
