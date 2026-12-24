-- Morph targets as a game uses them (docs/guides/Animation.md), on the test model Assets/Models/Morph.glb: the square
-- "Face" with the targets Bulge, Wide and Corner, "Twin" which draws the same mesh, and the skinned "Pillar".

local Model = "Assets/Models/Morph.glb"

local function load(t)
	local model = t.World:Instantiate(Model, {})
	return model, t.World:Find("Face"), t.World:Find("Twin")
end

Test("Morph: weights are read and set by name or number, per entity", { Tags = { "animation" },
	Run = function(t)
		local _, face, twin = load(t)
		t:ExpectEq(Animation.GetMorphWeight(face, "Bulge"), 0)
		t:ExpectEq(Animation.GetMorphWeight(twin, 1), 1)
		Animation.SetMorphWeight(face, "Wide", 0.5)
		Animation.SetMorphWeight(face, 3, -0.25)
		local weights = Animation.GetMorphWeights(face)
		t:ExpectEq(weights.Wide, 0.5)
		t:ExpectEq(weights.Corner, -0.25)
		t:ExpectEq(Animation.GetMorphWeight(twin, "Wide"), 0)
		t:ExpectEq(face:Get("MorphWeights").Weights[2], 0.5)

		-- Without the component the mesh's default weights count, and setting one brings it back.
		face:Remove("MorphWeights")
		t:ExpectEq(Animation.GetMorphWeight(face, "Wide"), 0)
		Animation.SetMorphWeight(face, "Wide", 2)
		t:ExpectEq(#face:Get("MorphWeights").Weights, 3)
	end })

Test("Morph: a wrong target, weight or entity is an error that changes nothing", { Tags = { "animation" },
	Run = function(t)
		local model, face = load(t)
		t:ExpectError(function() Animation.SetMorphWeight(face, "Bulg", 1) end, "did you mean 'Bulge'?")
		t:ExpectError(function() Animation.SetMorphWeight(face, 4, 1) end, "from 1 to 3")
		t:ExpectError(function() Animation.SetMorphWeight(face, 0, 1) end, "from 1 to 3")
		t:ExpectError(function() Animation.SetMorphWeight(face, "Bulge", 0 / 0) end, "the weight")
		t:ExpectError(function() Animation.GetMorphWeights(model) end, "draws no mesh with morph targets")
		t:ExpectError(function() return Animation.GetMorphWeights(face).Buldge end, "did you mean 'Bulge'?")
		t:ExpectEq(Animation.GetMorphWeight(face, "Bulge"), 0)
	end })

Test("Morph: a clip and a tween move the weights", { Tags = { "animation" },
	Run = function(t)
		local model, face, twin = load(t)
		-- The clips of the face are the model root's; the pillar's belong to the animator of its skeleton.
		Animation.Play(model, "smile", { Loop = false })
		t:Tick(30)
		t:ExpectNear(Animation.GetMorphWeight(face, "Bulge"), 1, 0.0001)
		t:ExpectNear(Animation.GetMorphWeight(face, "Corner"), 0.5, 0.0001)
		t:ExpectEq(Animation.GetMorphWeight(twin, "Bulge"), 1)
		Animation.Stop(model)
		t:Tick(1)
		t:ExpectEq(Animation.GetMorphWeight(face, "Bulge"), 0)

		Animation.Tween(face, "MorphWeights.Weights.2", 1, 0.5)
		t:Tick(30)
		t:ExpectNear(Animation.GetMorphWeight(face, "Wide"), 1, 0.0001)

		local frame = t.World:Find("Frame")
		Animation.Play(frame, "bend")
		t:Tick(30)
		t:ExpectNear(Animation.GetMorphWeight(t.World:Find("Pillar"), "Swell"), 1, 0.0001)
	end })
