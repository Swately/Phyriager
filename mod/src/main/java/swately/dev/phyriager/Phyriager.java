package swately.dev.phyriager;

import net.fabricmc.api.ModInitializer;

import org.slf4j.Logger;
import org.slf4j.LoggerFactory;

/**
 * Common-side mod entrypoint.
 *
 * <p><b>It deliberately wires almost nothing (2026-08-06, SERVERBOT P3).</b> Phyriager plays as a
 * CLIENT connected to a dedicated server, so everything that drives the agent — perception,
 * command application, the tick hook, the {@code /phyriager} command — moved to
 * {@code PhyriagerClient} and the client sourceset. Registering them here was the bug that made
 * {@code /phyriager} invisible in-game: {@code CommandRegistrationCallback} registered into a
 * dispatcher the remote server does not share, and {@code ServerTickEvents.END_SERVER_TICK} never
 * fires without an integrated server. The mod loaded; the half that does the work was asleep.
 *
 * <p>What is left here is what genuinely belongs on both sides, or on neither.
 */
public class Phyriager implements ModInitializer {
	public static final String MOD_ID = "phyriager";

	// This logger is used to write text to the console and the log file.
	// It is considered best practice to use your mod id as the logger's name.
	public static final Logger LOGGER = LoggerFactory.getLogger(MOD_ID);

	@Override
	public void onInitialize() {
		LOGGER.info("[Phyriager] common init — the agent runs client-side; see PhyriagerClient.");

		// Build-phase supervisor command channel — a file side channel WHOLLY SEPARATE from the
		// agent's grifo (the firewall). Gated on the SUPERVISOR_MODE.enabled marker; dead without it.
		//
		// NOTE (VISION / PERCEPTION_CONTRACT amendment 2026-08-02): this channel dispatches at
		// server-console permission and is an explicit bypass of the honesty model. On a CLIENT
		// there is no such dispatcher, so it is inert here by construction — which is the desired
		// outcome, and why it has not been ported. Installing a server-side component to revive it
		// inside a shared world is an OPEN operator decision, tracked as risk SR3.
		SupervisorCommands.register();
	}
}
