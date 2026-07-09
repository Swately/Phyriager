package swately.dev.phyriager.client.mixin;

import net.minecraft.client.Minecraft;
import net.minecraft.client.MouseHandler;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfoReturnable;
import swately.dev.phyriager.Voyager;

/**
 * FOCUS INDEPENDENCE (maintenance-class EXECUTION ENABLER — adds NO perception information;
 * the honesty contract is untouched: the agent still only breaks what it aims at, in real reach).
 *
 * <p>Minecraft gates CONTINUOUS block-breaking on WINDOW FOCUS. The game keeps ticking while
 * unfocused ({@code pauseOnLostFocus=false}) and {@code Minecraft.handleKeybinds()} still runs each
 * tick (it is gated only on no-screen/no-overlay, not focus), BUT that method computes:
 * <pre>
 *   continueAttack(screen == null &amp;&amp; keyAttack.isDown() &amp;&amp; mouseHandler.isMouseGrabbed());
 * </pre>
 * and the mouse is UNGRABBED whenever the window loses focus. So the brain can hold
 * {@code keyAttack} ({@link Voyager#cmdAttack} → {@code PhyriagerClient}) forever and the log/stone
 * never breaks unless the game window is focused — the agent freezes the instant the operator
 * alt-tabs away (this is the true root of the "elevation_wedge"/"chop-precision" stall). Verified
 * first-hand in the 1.21.11 mojmap client bytecode:
 * {@code Minecraft.handleKeybinds} → {@code MouseHandler.isMouseGrabbed()Z} → {@code continueAttack(Z)}.
 *
 * <p><b>Fix (least invasive that works):</b> while the agent is DRIVING and the window is NOT
 * focused, report the mouse as grabbed so MC's OWN mining path (continueAttack → block progress →
 * honest reach) runs unchanged. We do NOT re-drive {@code interactionManager.continueDestroyBlock}
 * ourselves — reusing the vanilla path means no new block-progress state to get wrong. Single-click
 * attack/use already work unfocused via {@code KeyMapping.consumeClick}; only the held-mining path
 * needed this. STRICT NO-OP otherwise: an inactive agent OR a focused window falls through to the
 * vanilla value, so normal human play and the focused-agent case are byte-for-byte untouched — the
 * operator reclaims control simply by focusing the window.
 */
@Mixin(MouseHandler.class)
public class FocusIndependenceMixin {

    @Inject(method = "isMouseGrabbed", at = @At("HEAD"), cancellable = true)
    private void phyriager$grabWhileAgentDrivesUnfocused(CallbackInfoReturnable<Boolean> cir) {
        if (!Voyager.active) return;                     // human play → vanilla, untouched
        final Minecraft mc = Minecraft.getInstance();
        if (mc != null && !mc.isWindowActive()) {        // ONLY the unfocused-agent anomaly
            cir.setReturnValue(Boolean.TRUE);            // let MC's own continueAttack run
        }
    }
}
