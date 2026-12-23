Test("Data: rows of a table are typed", { Tags = { "data" }, Run = function(t)
	local sword = Data.Get("Data/Items.csv", "Sword")
	t:ExpectEq(sword.Damage, 12)
	t:ExpectNear(sword.Weight, 2.5)
	t:ExpectFalse(sword.Magic)
	t:ExpectEq(Data.Get("Data/Items.csv", "Wand").Name, "Wand, short")
	local ids = {}
	for _, row in ipairs(Data.Rows("Data/Items.csv")) do
		ids[#ids + 1] = row.Id
	end
	t:ExpectEq(ids, { "Sword", "Wand" })
	t:ExpectTrue(Data.Has("Data/Items.csv", "Wand"))
	t:ExpectFalse(Data.Has("Data/Items.csv", "Bow"))
	t:ExpectError(function() Data.Get("Data/None.csv", "Sword") end, "None.csv")
end })
