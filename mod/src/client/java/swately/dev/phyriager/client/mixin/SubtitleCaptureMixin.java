package swately.dev.phyriager.client.mixin;

import net.minecraft.client.gui.components.SubtitleOverlay;
import net.minecraft.client.resources.sounds.SoundInstance;
import net.minecraft.client.sounds.WeighedSoundEvents;
import net.minecraft.network.chat.Component;
import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;
import swately.dev.phyriager.PhyriagerSound;

/**
 * Honest AUDITION. HEAD-injects {@code SubtitleOverlay.onPlaySound} — the exact hook the
 * vanilla subtitle HUD listens on — so the agent "hears" precisely what a player with
 * subtitles enabled would read: mob calls, footsteps, water, breaking, creeper hisses,
 * explosions. We only observe (no cancel, no behaviour change); the subtitle text + the
 * sound's world position are forwarded to {@link PhyriagerSound} for the perception publish.
 */
@Mixin(SubtitleOverlay.class)
public class SubtitleCaptureMixin {
    @Inject(method = "onPlaySound", at = @At("HEAD"))
    private void phyriager$capture(SoundInstance sound, WeighedSoundEvents soundSet, float range,
                                   CallbackInfo ci) {
        final Component sub = soundSet.getSubtitle();
        if (sub == null || sound.isRelative()) return;   // no subtitle, or positionless (UI/music)
        PhyriagerSound.record(sub.getString(), sound.getX(), sound.getZ());
    }
}
