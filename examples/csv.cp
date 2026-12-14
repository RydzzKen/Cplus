# Modul csv: parse, stringify, objek dengan header, dan file.
import "csv"

let text = "id,name,note\n1,\"Ayu, S.\",\"kata \"\"halo\"\"\"\n2,Budi,\n"

let rows = csv.parse(text)
print(len(rows), len(rows[0]))
print(rows[1][1], rows[1][2])
print(rows[2][2] == "")

print(csv.stringify([["a", "b c"], ["x\"y", "z"]]))

let objects = csv.parse_objects(text)
print(len(objects), objects[0]["name"], objects[1]["note"] == "")
print(csv.stringify(objects))

print(csv.stringify([["1", "2"]], {"header": ["id", "nilai"], "quote_all": true}))
