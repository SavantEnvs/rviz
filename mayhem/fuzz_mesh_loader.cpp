// Fuzz rviz::loadMeshFromResource (src/rviz/mesh_loader.cpp) on a mesh file, the way the RobotModel
// and Marker displays load a URDF/marker mesh_resource: the input is written to a scratch file,
// fetched through resource_retriever ("file://..."), imported by assimp, and turned into an Ogre mesh
// plus materials by rviz's buildMesh / loadMaterials / meshFromAssimpScene.
//
// Input layout: byte 0 selects the file extension from kExt (modulo its size), the rest is the file
// content. rviz itself dispatches on the extension: ".stl"/".stlb" get Ogre's default material, and
// every other format goes through loadMaterials' loop over the aiMaterial properties ($clr.*,
// $mat.*, $tex.file -> loadTexture), which is the material data an untrusted mesh carries. ".mesh"
// (Ogre's own binary format) is not in the table: rviz only hands it to Ogre's MeshSerializer.
//
// Ogre runs without a render system: Ogre::Root plus Ogre's own CPU managers, DefaultHardwareBuffer-
// Manager (vertex/index buffers for buildMesh) and DefaultTextureManager (Ogre's "offline processing"
// texture manager, whose textures are no-ops), so loadTexture's TextureManager calls are real and
// the $tex.file branch runs. No image codec plugin is loaded, so Image::load throws an Ogre::Exception
// that loadTexture catches and logs, as rviz does for an unreadable texture. Texture paths resolve
// next to the mesh, inside a private scratch directory.
//
// Per input: the scratch file is removed again, and the mesh, the "<resource>Material<i>" materials
// and every texture rviz registered are removed, so no state carries over between inputs.
#include <rviz/mesh_loader.h>

#include <OgreDefaultHardwareBufferManager.h>
#include <OgreLogManager.h>
#include <OgreMaterialManager.h>
#include <OgreMeshManager.h>
#include <OgreRoot.h>
#include <OgreSubMesh.h>
#include <OgreTextureManager.h>

#include <ros/console.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>
#include <vector>

// Formats a URDF or Marker mesh_resource uses in practice (STL, COLLADA, OBJ) plus other assimp
// formats with materials. ".STL" checks rviz lower-cases the extension before comparing it.
static const char* const kExt[] = {".stl", ".dae", ".obj", ".ply", ".off", ".3ds", ".glb", ".stlb", ".STL"};
static const size_t kNumExt = sizeof(kExt) / sizeof(kExt[0]);
static std::string g_dir;

extern "C" int LLVMFuzzerInitialize(int*, char***)
{
  ros::console::set_logger_level(ROSCONSOLE_DEFAULT_NAME, ros::console::levels::Fatal);
  Ogre::LogManager* log = new Ogre::LogManager();
  log->createLog("", true, false, true);
  new Ogre::Root("", "", "");
  new Ogre::DefaultHardwareBufferManager();
  new Ogre::DefaultTextureManager();
  // Root::initialise() would do this: it creates BaseWhite / BaseWhiteNoLighting, which
  // loadMaterials assigns to every STL sub-mesh.
  Ogre::MaterialManager::getSingleton().initialise();
  Ogre::ResourceGroupManager::getSingleton().initialiseAllResourceGroups();
  const char* tmp = getenv("TMPDIR");
  std::string templ = std::string((tmp && *tmp) ? tmp : "/tmp") + "/rviz_mesh_XXXXXX";
  std::vector<char> buf(templ.begin(), templ.end());
  buf.push_back('\0');
  if (!mkdtemp(buf.data()))
    abort();
  g_dir = buf.data();
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
  if (size < 1)
    return -1;
  const std::string path = g_dir + "/mesh" + kExt[data[0] % kNumExt];
  FILE* f = fopen(path.c_str(), "wb");
  if (!f)
    abort();
  if (size > 1 && fwrite(data + 1, 1, size - 1, f) != size - 1)
    abort();
  fclose(f);

  const std::string resource = "file://" + path;
  Ogre::MeshPtr mesh = rviz::loadMeshFromResource(resource);
  if (mesh)
  {
    // Walk what rviz built, as the Mesh shape does before attaching it to an entity.
    volatile size_t n = mesh->getNumSubMeshes();
    for (size_t i = 0; i < n; ++i)
      (void)mesh->getSubMesh(i)->getMaterialName();
    (void)mesh->getBounds();
    Ogre::MeshManager::getSingleton().remove(mesh);
  }
  unlink(path.c_str());
  // loadMaterials names every material after the resource path; drop them all.
  std::vector<Ogre::ResourceHandle> drop;
  auto it = Ogre::MaterialManager::getSingleton().getResourceIterator();
  while (it.hasMoreElements())
  {
    Ogre::ResourcePtr r = it.getNext();
    if (r->getName().compare(0, resource.size(), resource) == 0)
      drop.push_back(r->getHandle());
  }
  for (Ogre::ResourceHandle h : drop)
    Ogre::MaterialManager::getSingleton().remove(h);
  // Only loadTexture and the texture units loadMaterials creates register textures.
  Ogre::TextureManager::getSingleton().removeAll();
  return 0;
}
