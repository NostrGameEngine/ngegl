// Copyright 2026 Nostr Game Engine contributors. BSD-3-Clause.
package org.ngengine.xr.openxr;

import com.jme3.app.SimpleApplication;
import com.jme3.light.DirectionalLight;
import com.jme3.material.Material;
import com.jme3.math.ColorRGBA;
import com.jme3.math.Vector3f;
import com.jme3.renderer.OutputCompositor;
import com.jme3.renderer.pipeline.ComposableRenderPipeline;
import com.jme3.scene.Geometry;
import com.jme3.scene.shape.Box;
import com.jme3.system.AppSettings;

/**
 * Exercise the normal render loop against a real or simulated stereo runtime.
 */
public final class StereoSmoke extends SimpleApplication {
    private long deadline;
    private int phase;
    private boolean available;

    public static void main(String[] args) {
        AppSettings settings = new AppSettings(true);
        settings.setCustomRenderer(OpenXrDisplay.class);
        settings.setAudioRenderer(null);
        settings.setWindowSize(640, 480);
        settings.setDefaultSceneScale(2f / 3);
        settings.setDefaultSceneAutoScale(false);
        settings.setUpscalingMode(AppSettings.UpscalingMode.QUALITY);
        StereoSmoke app = new StereoSmoke();
        app.setSettings(settings);
        app.setShowSettings(false);
        app.setPauseOnLostFocus(false);
        app.start();
    }

    @Override
    public void simpleInitApp() {
        available = ((OpenXrDisplay) getContext()).getSession().getTemporalUpscaler() != null;
        deadline = System.nanoTime() + 60_000_000_000L;
        flyCam.setEnabled(false);
        setDisplayFps(false);
        setDisplayStatView(false);
        cam.setLocation(Vector3f.ZERO);
        cam.lookAtDirection(new Vector3f(0, 0, -1), Vector3f.UNIT_Y);
        cam.setFrustumPerspective(75, 1, .05f, 100);
        viewPort.setPipeline(ComposableRenderPipeline.createCompositorDeferredPipeline(assetManager));
        Geometry cube = new Geometry("Stereo reference", new Box(.3f, .3f, .3f));
        cube.setLocalTranslation(.1f, 0, -2);
        Material material = new Material(assetManager, "Common/MatDefs/Light/PBRLighting.j3md");
        material.setColor("BaseColor", new ColorRGBA(.95f, .25f, .03f, 1));
        material.setFloat("Roughness", .4f);
        cube.setMaterial(material);
        rootNode.attachChild(cube);
        rootNode.addLight(new DirectionalLight(new Vector3f(-1, -1, -1).normalizeLocal()));
    }

    @Override
    public void simpleUpdate(float tpf) {
        OpenXrDisplay display = (OpenXrDisplay) getContext();
        long submitted = display.getSession().getSubmittedProjectionCount();
        if (System.nanoTime() > deadline) {
            throw new IllegalStateException("Timed out after " + submitted + " projections");
        }
        if (submitted < (phase + 1) * 4) {
            return;
        }
        OutputCompositor compositor = renderer.getOutputCompositor();
        boolean fsr = compositor.getVulkanUpscaler() != null;
        if (!compositor.managesSceneReconstruction() || fsr != (phase != 1 && available)) {
            throw new IllegalStateException("Unexpected XR reconstruction mode");
        }
        System.out.println("Stereo projections " + submitted + " with "
                + (fsr ? compositor.getVulkanUpscaler() : "spatial presentation"));
        if (++phase == 3) {
            stop();
        } else {
            display.getSettings().setUpscalingMode(
                    phase == 1 ? AppSettings.UpscalingMode.FAST : AppSettings.UpscalingMode.QUALITY);
        }
    }

    @Override
    public void handleError(String message, Throwable failure) {
        System.err.println(message);
        failure.printStackTrace();
        System.exit(1);
    }
}
