/*
* Copyright (c) Galib Arrieta (aka lumbermixalot@github, aka galibzon@github).
*
* SPDX-License-Identifier: Apache-2.0 OR MIT
*
*/

#include <AzCore/Asset/AssetSerializer.h>
#include <AzCore/Serialization/SerializeContext.h>

#include <Atom/Feature/CoreLights/PhotometricValue.h>
#include <Atom/RPI.Public/Scene.h>
#include <Atom/RPI.Public/RPIUtils.h>
#include <Atom/RPI.Public/View.h>
#include <Atom/RPI.Public/ViewportContext.h>

#include <Renderer/CloudscapeFeatureProcessor.h>
#include "CloudscapeComponentController.h"

namespace VolumetricClouds
{
        void CloudscapeComponentConfig::Reflect(AZ::ReflectContext* context)
        {
            CloudscapeShaderConstantData::Reflect(context);

            if (auto serializeContext = azrtti_cast<AZ::SerializeContext*>(context))
            {
                serializeContext->Class<CloudscapeComponentConfig, AZ::ComponentConfig>()
                    ->Version(1)
                    ->Field("LowFreqTextureEntity", &CloudscapeComponentConfig::m_lowFreqTextureEntity)
                    ->Field("HighFreqTextureEntity", &CloudscapeComponentConfig::m_highFreqTextureEntity)
                    ->Field("SunEntity", &CloudscapeComponentConfig::m_sunEntity)
                    ->Field("AtmosphereEntity", &CloudscapeComponentConfig::m_atmosphereEntity)
                    ->Field("WeatherMap", &CloudscapeComponentConfig::m_weatherMap)
                    ->Field("ShaderConstantData", &CloudscapeComponentConfig::m_shaderConstantData)
                    ;

                if (auto editContext = serializeContext->GetEditContext())
                {
                    editContext->Class<CloudscapeComponentConfig>(
                        "CloudscapeComponentConfig", "Configuration data for the Volumetric Clouds Component.")
                        ->ClassElement(AZ::Edit::ClassElements::EditorData, "")
                        ->Attribute(AZ::Edit::Attributes::AutoExpand, true)
                        ->Attribute(AZ::Edit::Attributes::Visibility, AZ::Edit::PropertyVisibility::Show)
                        ->DataElement(AZ::Edit::UIHandlers::Default, &CloudscapeComponentConfig::m_lowFreqTextureEntity, "Low Frequency Texture Entity", "An entity that provides a, typically 128x128x128, Texture3D for sampling low frequency cloud-like data.")
                        ->DataElement(AZ::Edit::UIHandlers::Default, &CloudscapeComponentConfig::m_highFreqTextureEntity, "High Frequency Texture Entity", "An entity that provides a, typically 32x32x32, Texture3D for sampling high frequency cloud-like data.")
                        ->DataElement(AZ::Edit::UIHandlers::Default, &CloudscapeComponentConfig::m_weatherMap, "Weather Map", "Optional painted cloud map. Without it the cloud layers spread clouds procedurally. R: cover (black clear, mid-grey the layer cover, white twice the cover), B: share of layer thickness, A: density (mid-grey keeps the layer density).")
                        ->DataElement(AZ::Edit::UIHandlers::Default, &CloudscapeComponentConfig::m_sunEntity, "Sun Entity", "An entity with a Directional Light Component, representing the Sun. Defines sun light direction, color and angular diameter.")
                        ->DataElement(AZ::Edit::UIHandlers::Default, &CloudscapeComponentConfig::m_atmosphereEntity, "Atmosphere Entity", "An entity with a Sky Atmosphere Component. The clouds take the planet radius, the atmosphere geometry and the sky scale from it, and the sun light intensity becomes the sun illuminance of the clouds. Use the same sun entity as the Sky Atmosphere component.")
                        ->DataElement(AZ::Edit::UIHandlers::Default, &CloudscapeComponentConfig::m_shaderConstantData, "Shader Constants", "")
                        ;
                }
            }
        }

        void CloudscapeComponentController::Reflect(AZ::ReflectContext* context)
        {
            CloudscapeComponentConfig::Reflect(context);

            if (auto* serializeContext = azrtti_cast<AZ::SerializeContext*>(context))
            {
                // Register all the tuple types used below so that they marshal to/from python and Lua correctly.
                serializeContext->RegisterGenericType<AZStd::tuple<uint8_t, uint8_t>>();

                serializeContext->Class<CloudscapeComponentController>()
                    ->Version(1)
                    ->Field("Configuration", &CloudscapeComponentController::m_configuration)
                    ;

                if (auto editContext = serializeContext->GetEditContext())
                {

                    editContext->Class<CloudscapeComponentController>(
                        "CloudscapeComponentController", "")
                        ->ClassElement(AZ::Edit::ClassElements::EditorData, "")
                        ->Attribute(AZ::Edit::Attributes::AutoExpand, true)
                        ->DataElement(AZ::Edit::UIHandlers::Default, &CloudscapeComponentController::m_configuration, "Configuration", "")
                        ->Attribute(AZ::Edit::Attributes::Visibility, AZ::Edit::PropertyVisibility::ShowChildrenOnly)
                        ;
                }
            }

            AZ::BehaviorContext* behaviorContext = azrtti_cast<AZ::BehaviorContext*>(context);
            if (behaviorContext)
            {
                behaviorContext->EBus<VolumetricCloudsRequestBus>("VolumetricCloudsRequestBus")
                    ->Attribute(AZ::Script::Attributes::Scope, AZ::Script::Attributes::ScopeFlags::Common)
                    ->Attribute(AZ::Script::Attributes::Module, ScriptingModuleName)
                    ->Event("BeginCallBatch", &VolumetricCloudsRequestBus::Events::BeginCallBatch)
                    ->Event("IsCallBatching", &VolumetricCloudsRequestBus::Events::IsCallBatching)
                    ->Event("GetUVWScale", &VolumetricCloudsRequestBus::Events::GetUVWScale)
                    ->Event("SetUVWScale", &VolumetricCloudsRequestBus::Events::SetUVWScale)
                    ->Event("GetMaxMipLevels", &VolumetricCloudsRequestBus::Events::GetMaxMipLevels)
                    ->Event("SetMaxMipLevels", &VolumetricCloudsRequestBus::Events::SetMaxMipLevels)
                    // From  Lua
                    // local tuple = VolumetricCloudsRequestBus.Broadcast.GetRayMarchingSteps()
                    // Debug.Log("min=" .. tostring(tuple:Get0()) .. ", max=" .. tostring(tuple:Get1()))
                    // From Python
                    // stepsMin, stepsMax = volumetric_clouds.VolumetricCloudsRequestBus(bus.Broadcast, 'GetRayMarchingSteps')
                    // For more details see around line 676 of C:\GIT\o3de\Code\Framework\AzCore\AzCore\RTTI\AzStdOnDemandReflection.inl
                    ->Event("GetRayMarchingSteps", &VolumetricCloudsRequestBus::Events::GetRayMarchingSteps)
                    ->Event("SetRayMarchingSteps", &VolumetricCloudsRequestBus::Events::SetRayMarchingSteps)
                    ->Event("EndCallBatch", &VolumetricCloudsRequestBus::Events::EndCallBatch)
                    // Planetary data
                    ->Event("GetPlanetRadiusKm", &VolumetricCloudsRequestBus::Events::GetPlanetRadiusKm)
                    ->Event("SetPlanetRadiusKm", &VolumetricCloudsRequestBus::Events::SetPlanetRadiusKm)
                    ->Event("GetDistanceToCloudSlabKm", &VolumetricCloudsRequestBus::Events::GetDistanceToCloudSlabKm)
                    ->Event("SetDistanceToCloudSlabKm", &VolumetricCloudsRequestBus::Events::SetDistanceToCloudSlabKm)
                    ->Event("GetCloudSlabThicknessKm", &VolumetricCloudsRequestBus::Events::GetCloudSlabThicknessKm)
                    ->Event("SetCloudSlabThicknessKm", &VolumetricCloudsRequestBus::Events::SetCloudSlabThicknessKm)
                    ->Event("GetSunLightColorAndIntensity", &VolumetricCloudsRequestBus::Events::GetSunLightColorAndIntensity)
                    ->Event("SetSunLightColorAndIntensity", &VolumetricCloudsRequestBus::Events::SetSunLightColorAndIntensity)
                    ->Event("GetAmbientLightColorAndIntensity", &VolumetricCloudsRequestBus::Events::GetAmbientLightColorAndIntensity)
                    ->Event("SetAmbientLightColorAndIntensity", &VolumetricCloudsRequestBus::Events::SetAmbientLightColorAndIntensity)
                    // Weather data
                    ->Event("GetWeatherMapSizeKm", &VolumetricCloudsRequestBus::Events::GetWeatherMapSizeKm)
                    ->Event("SetWeatherMapSizeKm", &VolumetricCloudsRequestBus::Events::SetWeatherMapSizeKm)
                    ->Event("GetCloudCoverage", &VolumetricCloudsRequestBus::Events::GetCloudCoverage)
                    ->Event("SetCloudCoverage", &VolumetricCloudsRequestBus::Events::SetCloudCoverage)
                    ->Event("GetCloudDensity", &VolumetricCloudsRequestBus::Events::GetCloudDensity)
                    ->Event("SetCloudDensity", &VolumetricCloudsRequestBus::Events::SetCloudDensity)
                    ->Event("GetWindVelocity", &VolumetricCloudsRequestBus::Events::GetWindVelocity)
                    ->Event("SetWindVelocity", &VolumetricCloudsRequestBus::Events::SetWindVelocity)
                    ->Event("GetCloudTopShiftKm", &VolumetricCloudsRequestBus::Events::GetCloudTopShiftKm)
                    ->Event("SetCloudTopShiftKm", &VolumetricCloudsRequestBus::Events::SetCloudTopShiftKm)
                    // Cloud Material Properties
                    ->Event("GetCloudMaterialProperties", &VolumetricCloudsRequestBus::Events::GetCloudMaterialProperties)
                    ->Event("SetCloudMaterialProperties", &VolumetricCloudsRequestBus::Events::SetCloudMaterialProperties)
                    ;
            }
        }

        void CloudscapeComponentController::GetProvidedServices(AZ::ComponentDescriptor::DependencyArrayType& provided)
        {
            provided.push_back(AZ_CRC_CE("VolumetricCloudscapeService"));
        }

        void CloudscapeComponentController::GetIncompatibleServices(AZ::ComponentDescriptor::DependencyArrayType& incompatible)
        {
            incompatible.push_back(AZ_CRC_CE("VolumetricCloudscapeService"));
        }

        CloudscapeComponentController::CloudscapeComponentController() : m_directionalLightConfigChangedEventHandler([this]() { NotifySunLightDataChanged(); })
        {

        }

        CloudscapeComponentController::CloudscapeComponentController(const CloudscapeComponentConfig& config)
            : m_configuration(config), m_directionalLightConfigChangedEventHandler([this]() { NotifySunLightDataChanged(); })
        {
            m_prevConfiguration = m_configuration;
        }

        void CloudscapeComponentController::Activate(AZ::EntityId entityId)
        {
            if (VolumetricCloudsRequestBus::HasHandlers())
            {
                m_isActive = false;
                return;
            }
            m_isActive = true;
            VolumetricCloudsRequestBus::Handler::BusConnect();

            m_entityId = entityId;
            m_scene = AZ::RPI::Scene::GetSceneForEntityId(m_entityId);


            if (m_configuration.m_lowFreqTextureEntity.IsValid())
            {
                CloudTextureProviderNotificationBus::MultiHandler::BusConnect(m_configuration.m_lowFreqTextureEntity);
                AZ::Data::Instance<AZ::RPI::Image> image;
                CloudTextureProviderRequestBus::EventResult(image, m_configuration.m_lowFreqTextureEntity, &CloudTextureProviderRequestBus::Handler::GetCloudTextureImage);
                m_configuration.m_shaderConstantData.m_lowFrequencyNoiseTexture = image;
            }

            if (m_configuration.m_highFreqTextureEntity.IsValid())
            {
                CloudTextureProviderNotificationBus::MultiHandler::BusConnect(m_configuration.m_highFreqTextureEntity);
                AZ::Data::Instance<AZ::RPI::Image> image;
                CloudTextureProviderRequestBus::EventResult(image, m_configuration.m_highFreqTextureEntity, &CloudTextureProviderRequestBus::Handler::GetCloudTextureImage);
                m_configuration.m_shaderConstantData.m_highFrequencyNoiseTexture = image;
            }

            if (m_configuration.m_sunEntity.IsValid())
            {
                //FIXME. Validate the entity is actually activated.
                FetchAllSunLightData();
                AZ::TransformNotificationBus::Handler::BusConnect(m_configuration.m_sunEntity);
                AZ::Render::DirectionalLightRequestBus::Event(m_configuration.m_sunEntity, &AZ::Render::DirectionalLightRequests::BindConfigurationChangedEventHandler, m_directionalLightConfigChangedEventHandler);
            }

            auto textureAssetId = m_configuration.m_weatherMap.GetId();
            if (textureAssetId.IsValid())
            {
                AZ::Data::AssetBus::Handler::BusConnect(textureAssetId);
                m_configuration.m_weatherMap.QueueLoad();
            }

            m_prevConfiguration = m_configuration;
            EnableFeatureProcessor();
            m_atmosphereWaitSeconds = 0.0f;
            AZ::TickBus::Handler::BusConnect();

            auto viewportContextInterface = AZ::Interface<AZ::RPI::ViewportContextRequestsInterface>::Get();
            auto viewportContext = viewportContextInterface->GetViewportContextByScene(m_scene);
            AZ::RPI::ViewportContextIdNotificationBus::Handler::BusConnect(viewportContext->GetId());

        }

        void CloudscapeComponentController::Deactivate()
        {
            if (!m_isActive)
            {
                return;
            }

            VolumetricCloudsRequestBus::Handler::BusDisconnect();
            AZ::TickBus::Handler::BusDisconnect();
            AZ::RPI::ViewportContextIdNotificationBus::Handler::BusDisconnect();
            m_directionalLightConfigChangedEventHandler.Disconnect();
            AZ::TransformNotificationBus::Handler::BusDisconnect();
            AZ::Data::AssetBus::Handler::BusDisconnect();
            CloudTextureProviderNotificationBus::MultiHandler::BusDisconnect();
            m_entityId = AZ::EntityId(AZ::EntityId::InvalidEntityId);
            if (m_cloudscapeFeatureProcessor)
            {
                m_scene->DisableFeatureProcessor<CloudscapeFeatureProcessor>();
                m_cloudscapeFeatureProcessor = nullptr;
                m_scene = nullptr;
            }
            m_isActive = false;
        }

        void CloudscapeComponentController::SetConfiguration(const CloudscapeComponentConfig& config)
        {
            m_configuration = config;
            m_prevConfiguration = config;
        }

        const CloudscapeComponentConfig& CloudscapeComponentController::GetConfiguration() const
        {
            return m_configuration;
        }

        void CloudscapeComponentController::OnConfigurationChanged()
        {
            if (!m_isActive)
            {
                m_prevConfiguration = m_configuration;
                return;
            }

            bool doUpdate = false;

            auto weatherMapAssetId = m_configuration.m_weatherMap.GetId();
            auto prevWeatherMapAssetId = m_prevConfiguration.m_weatherMap.GetId();
            if (weatherMapAssetId.IsValid() && (weatherMapAssetId != prevWeatherMapAssetId))
            {
                AZ::Data::AssetBus::Handler::BusDisconnect();

                // Let's disable whatever weatherMap we have at the moment.
                doUpdate = true;
                if (m_configuration.m_shaderConstantData.m_weatherMap)
                {
                    m_configuration.m_shaderConstantData.m_weatherMap.reset();
                }
                AZ::Data::AssetBus::Handler::BusConnect(weatherMapAssetId);
                m_configuration.m_weatherMap.QueueLoad();
            }
            else if (!weatherMapAssetId.IsValid() && prevWeatherMapAssetId.IsValid())
            {
                // Карта погоды необязательна: без неё покрытие задают слои.
                AZ::Data::AssetBus::Handler::BusDisconnect();
                m_configuration.m_shaderConstantData.m_weatherMap.reset();
                doUpdate = true;
            }

            if (m_cloudscapeFeatureProcessor)
            {
                if (m_prevConfiguration.m_lowFreqTextureEntity != m_configuration.m_lowFreqTextureEntity)
                {
                    doUpdate = true;
                    if (m_prevConfiguration.m_lowFreqTextureEntity.IsValid())
                    {
                        CloudTextureProviderNotificationBus::MultiHandler::BusDisconnect(m_prevConfiguration.m_lowFreqTextureEntity);
                        m_configuration.m_shaderConstantData.m_lowFrequencyNoiseTexture.reset();
                    }

                    if (m_configuration.m_lowFreqTextureEntity.IsValid())
                    {
                        CloudTextureProviderNotificationBus::MultiHandler::BusConnect(m_configuration.m_lowFreqTextureEntity);
                        AZ::Data::Instance<AZ::RPI::Image> image;
                        CloudTextureProviderRequestBus::EventResult(image, m_configuration.m_lowFreqTextureEntity, &CloudTextureProviderRequestBus::Handler::GetCloudTextureImage);
                        m_configuration.m_shaderConstantData.m_lowFrequencyNoiseTexture = image;
                    }
                }

                if (m_prevConfiguration.m_highFreqTextureEntity != m_configuration.m_highFreqTextureEntity)
                {
                    doUpdate = true;
                    if (m_prevConfiguration.m_highFreqTextureEntity.IsValid())
                    {
                        CloudTextureProviderNotificationBus::MultiHandler::BusDisconnect(m_prevConfiguration.m_highFreqTextureEntity);
                        m_configuration.m_shaderConstantData.m_highFrequencyNoiseTexture.reset();
                    }

                    if (m_configuration.m_highFreqTextureEntity.IsValid())
                    {
                        CloudTextureProviderNotificationBus::MultiHandler::BusConnect(m_configuration.m_highFreqTextureEntity);

                        AZ::Data::Instance<AZ::RPI::Image> image;
                        CloudTextureProviderRequestBus::EventResult(image, m_configuration.m_highFreqTextureEntity, &CloudTextureProviderRequestBus::Handler::GetCloudTextureImage);
                        m_configuration.m_shaderConstantData.m_highFrequencyNoiseTexture = image;

                    }
                }

                if (m_prevConfiguration.m_sunEntity != m_configuration.m_sunEntity)
                {
                    doUpdate = true;
                    if (m_prevConfiguration.m_sunEntity.IsValid())
                    {
                        AZ::TransformNotificationBus::Handler::BusDisconnect(m_prevConfiguration.m_sunEntity);
                        m_directionalLightConfigChangedEventHandler.Disconnect();
                    }

                    if (m_configuration.m_sunEntity.IsValid())
                    {
                        FetchAllSunLightData();
                        AZ::TransformNotificationBus::Handler::BusConnect(m_configuration.m_sunEntity);
                        AZ::Render::DirectionalLightRequestBus::Event(m_configuration.m_sunEntity, &AZ::Render::DirectionalLightRequests::BindConfigurationChangedEventHandler, m_directionalLightConfigChangedEventHandler);
                    }
                }
                
                if (m_prevConfiguration.m_atmosphereEntity != m_configuration.m_atmosphereEntity)
                {
                    doUpdate = true;
                    m_atmosphereWaitSeconds = 0.0f;
                    m_atmosphereLinkWarned = false;
                    m_sunMismatchWarned = false;
                    if (!m_configuration.m_atmosphereEntity.IsValid())
                    {
                        // Ссылку сняли: шейдер снова получает значения без атмосферы.
                        auto& data = m_configuration.m_shaderConstantData;
                        data.m_linkedToAtmosphere = false;
                        data.m_skyLightParams = AZ::Vector4(CloudscapeShaderConstantData::DefaultAtmospherePlanetRadiusKm,
                            CloudscapeShaderConstantData::DefaultAtmospherePlanetRadiusKm + CloudscapeShaderConstantData::DefaultAtmosphereHeightKm,
                            0.0f, SkyAtmosphere::SkySceneExposure);
                        data.m_sunLightParams = AZ::Vector4(CloudscapeShaderConstantData::DefaultSunAngularRadiusRad, 1.0f, 0.0f, 0.0f);
                    }
                }

                if (m_prevConfiguration.m_shaderConstantData != m_configuration.m_shaderConstantData)
                {
                    doUpdate = true;
                }

                if (doUpdate)
                {
                    SubmitShaderConstantData();
                }

            }

            m_prevConfiguration = m_configuration;
        }

        void CloudscapeComponentController::EnableFeatureProcessor()
        {
            if (m_scene)
            {
                m_cloudscapeFeatureProcessor = m_scene->EnableFeatureProcessor<CloudscapeFeatureProcessor>();
            }

            AZ_Assert(!!m_cloudscapeFeatureProcessor, "Failed to enable CloudscapeFeatureProcessor");
            //m_cloudscapeFeatureProcessor->UpdateColor(m_configuration.m_color);
        }

        void CloudscapeComponentController::SubmitShaderConstantData()
        {
            if (m_isBatchingShaderConstantChanges)
            {
                return;
            }
            if (m_cloudscapeFeatureProcessor)
            {
                const uint32_t imageMipLevels = m_configuration.m_shaderConstantData.m_lowFrequencyNoiseTexture
                    ? m_configuration.m_shaderConstantData.m_lowFrequencyNoiseTexture->GetDescriptor().m_mipLevels
                    : 1;
                uint32_t maxMipLevels = AZStd::min(imageMipLevels, m_configuration.m_shaderConstantData.m_maxMipLevels);
                m_configuration.m_shaderConstantData.m_clampedMipLevels = AZStd::max(1u, maxMipLevels);
                m_cloudscapeFeatureProcessor->UpdateShaderConstantData(m_configuration.m_shaderConstantData);
            }
        }

        //////////////////////////////////////////////////////////////////
        //! CloudTextureProviderNotificationBus overrides START...
        void CloudscapeComponentController::OnCloudTextureImageReady(AZ::Data::Instance<AZ::RPI::Image> image)
        {
            auto entityId = *CloudTextureProviderNotificationBus::GetCurrentBusId();
            if (entityId == m_configuration.m_lowFreqTextureEntity)
            {
                m_configuration.m_shaderConstantData.m_lowFrequencyNoiseTexture = image;
            }
            else if (entityId == m_configuration.m_highFreqTextureEntity)
            {
                m_configuration.m_shaderConstantData.m_highFrequencyNoiseTexture = image;
            }

            SubmitShaderConstantData();

        }

        //! CloudTextureProviderNotificationBus overrides END ...
        //////////////////////////////////////////////////////////////////

        void CloudscapeComponentController::OnAssetStateChanged(AZ::Data::Asset<AZ::Data::AssetData> asset, [[maybe_unused]] bool isReload)
        {
            if (m_configuration.m_weatherMap.GetId() == asset.GetId())
            {
                AZ_Info(LogName, "The weather map texture asset is ready: %s", asset.GetHint().c_str());
                m_configuration.m_weatherMap = asset;
                // Вызов исполняется в следующем тике: уровень могут успеть
                // выгрузить, и ассет карты станет пустым.
                auto updateTexture = [this]()
                {
                    if (m_cloudscapeFeatureProcessor && m_configuration.m_weatherMap.IsReady())
                    {
                        m_configuration.m_shaderConstantData.m_weatherMap = AZ::RPI::StreamingImage::FindOrCreate(m_configuration.m_weatherMap);
                        m_cloudscapeFeatureProcessor->UpdateShaderConstantData(m_configuration.m_shaderConstantData);
                    }
                };
                AZ::TickBus::QueueFunction(AZStd::move(updateTexture));
            } 
            //else if (m_shaderAsset.GetId() == asset.GetId())
            //{
            //    AZ_Info(LogName, "The shader asset is ready: %s", asset.GetHint().c_str());
            //    m_shaderAsset = asset;
            //    auto enableFeatureProcessor = [this]()
            //    {
            //        EnableFeatureProcessor();
            //    };
            //    AZ::TickBus::QueueFunction(AZStd::move(enableFeatureProcessor));
            //}
        }

        ////////////////////////////////////////////////////////////////////////
        //! Data::AssetBus START
        void CloudscapeComponentController::OnAssetReady(AZ::Data::Asset<AZ::Data::AssetData> asset)
        {
            const bool isReload = false;
            OnAssetStateChanged(asset, isReload);
        }

        void CloudscapeComponentController::OnAssetReloaded(AZ::Data::Asset<AZ::Data::AssetData> asset)
        {
            const bool isReload = true;
            OnAssetStateChanged(asset, isReload);
        }
        //! Data::AssetBus END
        ////////////////////////////////////////////////////////////////////////


        ////////////////////////////////////////////////////////////////////
        //! AZ::TransformNotificationBus::Handler
        void CloudscapeComponentController::OnTransformChanged(const AZ::Transform& /*local*/, const AZ::Transform& worldTM)
        {
            m_configuration.m_shaderConstantData.m_directionTowardsTheSun = -worldTM.GetBasisY();
            if (m_cloudscapeFeatureProcessor)
            {
                m_cloudscapeFeatureProcessor->UpdateShaderConstantData(m_configuration.m_shaderConstantData);
            }
        }
        ////////////////////////////////////////////////////////////////////

        void CloudscapeComponentController::FetchAllSunLightData()
        {
            AZ::Transform worldTM = AZ::Transform::CreateIdentity();
            AZ::TransformBus::EventResult(worldTM, m_configuration.m_sunEntity, &AZ::TransformBus::Events::GetWorldTM);
            m_configuration.m_shaderConstantData.m_directionTowardsTheSun = -worldTM.GetBasisY();

            AZ::Color sunColor = AZ::Color::CreateOne();
            AZ::Render::DirectionalLightRequestBus::EventResult(sunColor, m_configuration.m_sunEntity, &AZ::Render::DirectionalLightRequests::GetColor);
            m_configuration.m_shaderConstantData.m_sunColor = sunColor.GetAsVector3();
        }

        void CloudscapeComponentController::NotifySunLightDataChanged()
        {
            AZ::Color sunColor = AZ::Color::CreateOne();
            AZ::Render::DirectionalLightRequestBus::EventResult(sunColor, m_configuration.m_sunEntity, &AZ::Render::DirectionalLightRequests::GetColor);
            const AZ::Vector3 newColor = sunColor.GetAsVector3();
            if (newColor.IsClose(m_configuration.m_shaderConstantData.m_sunColor))
            {
                return;
            }

            m_configuration.m_shaderConstantData.m_sunColor = newColor;
            if (m_cloudscapeFeatureProcessor)
            {
                m_cloudscapeFeatureProcessor->UpdateShaderConstantData(m_configuration.m_shaderConstantData);
            }
        }

        // Читает у связанных сущностей данные, которых нет в настройках
        // компонента: геометрию и яркость неба, свет солнца. Шина атмосферы
        // не сообщает об изменениях, поэтому чтение идёт каждый кадр, а
        // шейдер получает только изменившееся.
        bool CloudscapeComponentController::RefreshEnvironmentData(float deltaTime)
        {
            auto& data = m_configuration.m_shaderConstantData;
            const AZ::EntityId atmosphereEntity = m_configuration.m_atmosphereEntity;
            if (!atmosphereEntity.IsValid())
            {
                return false;
            }
            if (!SkyAtmosphere::SkyAtmosphereRequestBus::HasHandlers(atmosphereEntity))
            {
                // Атмосфера может активироваться позже облаков.
                m_atmosphereWaitSeconds += deltaTime;
                if (!m_atmosphereLinkWarned && m_atmosphereWaitSeconds > 5.0f)
                {
                    m_atmosphereLinkWarned = true;
                    AZ_Warning(LogName, false,
                        "Atmosphere entity %s has no active Sky Atmosphere component. The clouds keep their own atmosphere values.",
                        atmosphereEntity.ToString().c_str());
                }
                return false;
            }

            float planetRadiusKm = 0.0f;
            float atmosphereHeightKm = 0.0f;
            AZ::Vector3 luminanceFactor = AZ::Vector3::CreateZero();
            AZ::EntityId skySunEntity;
            SkyAtmosphere::SkyAtmosphereRequestBus::EventResult(planetRadiusKm, atmosphereEntity,
                &SkyAtmosphere::SkyAtmosphereRequests::GetPlanetRadius);
            SkyAtmosphere::SkyAtmosphereRequestBus::EventResult(atmosphereHeightKm, atmosphereEntity,
                &SkyAtmosphere::SkyAtmosphereRequests::GetAtmosphereHeight);
            SkyAtmosphere::SkyAtmosphereRequestBus::EventResult(luminanceFactor, atmosphereEntity,
                &SkyAtmosphere::SkyAtmosphereRequests::GetLuminanceFactor);
            SkyAtmosphere::SkyAtmosphereRequestBus::EventResult(skySunEntity, atmosphereEntity,
                &SkyAtmosphere::SkyAtmosphereRequests::GetSunEntityId);
            if (!(planetRadiusKm > 0.0f) || !(atmosphereHeightKm > 0.0f))
            {
                AZ_WarningOnce(LogName, false,
                    "Atmosphere entity %s reports planet radius %g km and atmosphere height %g km. The clouds keep their own values.",
                    atmosphereEntity.ToString().c_str(), planetRadiusKm, atmosphereHeightKm);
                return false;
            }
            if (!m_sunMismatchWarned && skySunEntity.IsValid() && skySunEntity != m_configuration.m_sunEntity)
            {
                m_sunMismatchWarned = true;
                AZ_Warning(LogName, false,
                    "The atmosphere %s takes the sun from %s, the clouds from %s. The sky and the clouds follow different suns.",
                    atmosphereEntity.ToString().c_str(), skySunEntity.ToString().c_str(), m_configuration.m_sunEntity.ToString().c_str());
            }

            // Освещённость солнца берут в единицах, в которых свет светит
            // геометрию сцены: свойство интенсивности света может быть
            // экспоненциальным (Ev100).
            AZ::Vector3 sunColor = data.m_sunColor;
            float sunIlluminance = data.m_sunLightIntensity;
            float sunAngularRadiusRad = CloudscapeShaderConstantData::DefaultSunAngularRadiusRad;
            if (AZ::Render::DirectionalLightRequestBus::HasHandlers(m_configuration.m_sunEntity))
            {
                float intensity = 0.0f;
                AZ::Render::PhotometricUnit intensityMode = AZ::Render::PhotometricUnit::Lux;
                float angularDiameterDeg = 0.5f;
                AZ::Color lightColor = AZ::Color::CreateOne();
                AZ::Render::DirectionalLightRequestBus::EventResult(intensity, m_configuration.m_sunEntity,
                    &AZ::Render::DirectionalLightRequests::GetIntensity);
                AZ::Render::DirectionalLightRequestBus::EventResult(intensityMode, m_configuration.m_sunEntity,
                    &AZ::Render::DirectionalLightRequests::GetIntensityMode);
                AZ::Render::DirectionalLightRequestBus::EventResult(angularDiameterDeg, m_configuration.m_sunEntity,
                    &AZ::Render::DirectionalLightRequests::GetAngularDiameter);
                AZ::Render::DirectionalLightRequestBus::EventResult(lightColor, m_configuration.m_sunEntity,
                    &AZ::Render::DirectionalLightRequests::GetColor);
                const AZ::Render::PhotometricValue photometric(intensity, AZ::Color::CreateOne(), intensityMode);
                sunIlluminance = photometric.GetCombinedRgb<AZ::Render::PhotometricUnit::Lux>().GetR() * data.m_sunLightIntensity;
                // Полутень тени планеты в облаках: диск солнца и запас на рефракцию.
                sunAngularRadiusRad = 0.5f * AZ::DegToRad(angularDiameterDeg) + 0.0006f;
                sunColor = lightColor.GetAsVector3();
            }

            // Сумеречный пол следует за яркостью неба: она равна произведению
            // множителя атмосферы на масштаб единиц сцены.
            const float twilightScale = 0.2126f * luminanceFactor.GetX()
                + 0.7152f * luminanceFactor.GetY() + 0.0722f * luminanceFactor.GetZ();

            bool changed = false;
            const auto assign = [&changed](auto& target, const auto& value)
            {
                if (!(target == value))
                {
                    target = value;
                    changed = true;
                }
            };
            assign(data.m_linkedToAtmosphere, true);
            assign(data.m_planetRadiusKm, planetRadiusKm);
            assign(data.m_skyLightParams, AZ::Vector4(planetRadiusKm, planetRadiusKm + atmosphereHeightKm, 0.0f,
                SkyAtmosphere::SkySceneExposure));
            assign(data.m_sunLightParams, AZ::Vector4(sunAngularRadiusRad, twilightScale, 0.0f, 0.0f));
            assign(data.m_sunColor, sunColor);
            assign(data.m_sunLightIlluminance, sunIlluminance);
            return changed;
        }

        void CloudscapeComponentController::OnTick(float deltaTime, [[maybe_unused]] AZ::ScriptTimePoint time)
        {
            if (!m_isActive || !m_cloudscapeFeatureProcessor)
            {
                return;
            }
            if (RefreshEnvironmentData(deltaTime))
            {
                SubmitShaderConstantData();
            }
        }

        //! RPI::ViewportContextIdNotificationBus
        void CloudscapeComponentController::OnViewportSizeChanged([[maybe_unused]] AzFramework::WindowSize size)
        {
            // Feature processor сам пересоздаёт текстуры по размеру вьюпорта
            // в Simulate. Пересоздание всего feature processor здесь ломало
            // облака: новые проходы получают имена старых, которые ещё стоят
            // в очереди на удаление, и поиск прохода по имени находит старый.
        }

        /////////////////////////////////////////////////////////
        // VolumetricCloudsRequestBus::Handler overrides START
        void CloudscapeComponentController::BeginCallBatch()
        {
            m_isBatchingShaderConstantChanges = true;
        }

        bool CloudscapeComponentController::IsCallBatching()
        {
            return m_isBatchingShaderConstantChanges;
        }

        float CloudscapeComponentController::GetUVWScale()
        {
            return m_configuration.m_shaderConstantData.m_uvwScale;
        }

        void CloudscapeComponentController::SetUVWScale(float uvwScale)
        {
            m_configuration.m_shaderConstantData.m_uvwScale = uvwScale;
            SubmitShaderConstantData();
        }

        uint32_t CloudscapeComponentController::GetMaxMipLevels()
        {
            return m_configuration.m_shaderConstantData.m_maxMipLevels;
        }

        void CloudscapeComponentController::SetMaxMipLevels(uint32_t maxMipLevels)
        {
            m_configuration.m_shaderConstantData.m_maxMipLevels = maxMipLevels;
            SubmitShaderConstantData();
        }

        AZStd::tuple<uint8_t, uint8_t> CloudscapeComponentController::GetRayMarchingSteps()
        {
            const auto minSteps = AZStd::min(m_configuration.m_shaderConstantData.m_minRayMarchingSteps, m_configuration.m_shaderConstantData.m_maxRayMarchingSteps);
            const auto maxSteps = AZStd::max(m_configuration.m_shaderConstantData.m_minRayMarchingSteps, m_configuration.m_shaderConstantData.m_maxRayMarchingSteps);
            return AZStd::make_tuple(minSteps, maxSteps);
        }

        void CloudscapeComponentController::SetRayMarchingSteps(uint8_t min, uint8_t max)
        {
            m_configuration.m_shaderConstantData.m_minRayMarchingSteps = min;
            m_configuration.m_shaderConstantData.m_maxRayMarchingSteps = max;
            SubmitShaderConstantData();
        }

        float CloudscapeComponentController::GetPlanetRadiusKm()
        {
            return m_configuration.m_shaderConstantData.m_planetRadiusKm;
        }

        void CloudscapeComponentController::SetPlanetRadiusKm(float radiusKm)
        {
            m_configuration.m_shaderConstantData.m_planetRadiusKm = radiusKm;
            SubmitShaderConstantData();
        }

        // Слой облаков охватывает включённые слои типов облаков. Сеттеры
        // слоя действуют, только когда все слои типов выключены.
        float CloudscapeComponentController::GetDistanceToCloudSlabKm()
        {
            float baseKm = 0.0f;
            float thicknessKm = 0.0f;
            m_configuration.m_shaderConstantData.GetEffectiveSlab(baseKm, thicknessKm);
            return baseKm;
        }

        void CloudscapeComponentController::SetDistanceToCloudSlabKm(float distanceKm)
        {
            m_configuration.m_shaderConstantData.m_cloudSlabDistanceAboveSeaLevelKm = distanceKm;
            SubmitShaderConstantData();
        }

        float CloudscapeComponentController::GetCloudSlabThicknessKm()
        {
            float baseKm = 0.0f;
            float thicknessKm = 0.0f;
            m_configuration.m_shaderConstantData.GetEffectiveSlab(baseKm, thicknessKm);
            return thicknessKm;
        }

        void CloudscapeComponentController::SetCloudSlabThicknessKm(float thicknessKm)
        {
            m_configuration.m_shaderConstantData.m_cloudSlabThicknessKm = thicknessKm;
            SubmitShaderConstantData();
        }
        
        AZ::Color CloudscapeComponentController::GetSunLightColorAndIntensity()
        {
            return AZ::Color::CreateFromVector3AndFloat(m_configuration.m_shaderConstantData.m_sunColor,
                m_configuration.m_shaderConstantData.m_sunLightIntensity);
        }
        
        void CloudscapeComponentController::SetSunLightColorAndIntensity(const AZ::Color& rgbColorAlphaIntensity)
        {
            m_configuration.m_shaderConstantData.m_sunColor = rgbColorAlphaIntensity.GetAsVector3();
            m_configuration.m_shaderConstantData.m_sunLightIntensity = rgbColorAlphaIntensity.GetA();
            SubmitShaderConstantData();
        }
        
        AZ::Color CloudscapeComponentController::GetAmbientLightColorAndIntensity()
        {
            AZ::Color color = m_configuration.m_shaderConstantData.m_ambientLightColor;
            color.SetA(m_configuration.m_shaderConstantData.m_ambientLightIntensity);
            return color;
        }
        
        void CloudscapeComponentController::SetAmbientLightColorAndIntensity(const AZ::Color& rgbColorAlphaIntensity)
        {
            m_configuration.m_shaderConstantData.m_ambientLightColor = rgbColorAlphaIntensity;
            m_configuration.m_shaderConstantData.m_ambientLightIntensity = rgbColorAlphaIntensity.GetA();
            SubmitShaderConstantData();
        }

        float CloudscapeComponentController::GetWeatherMapSizeKm()
        {
            return m_configuration.m_shaderConstantData.m_weatherMapSizeKm;
        }

        void CloudscapeComponentController::SetWeatherMapSizeKm(float mapSizeKm)
        {
            m_configuration.m_shaderConstantData.m_weatherMapSizeKm = mapSizeKm;
            SubmitShaderConstantData();

        }

        float CloudscapeComponentController::GetCloudCoverage()
        {
            return m_configuration.m_shaderConstantData.m_globalCloudCoverage;
        }

        void CloudscapeComponentController::SetCloudCoverage(float coverage)
        {
            m_configuration.m_shaderConstantData.m_globalCloudCoverage = coverage;
            SubmitShaderConstantData();
        }

        float CloudscapeComponentController::GetCloudDensity()
        {
            return m_configuration.m_shaderConstantData.m_globalCloudDensity;
        }

        void CloudscapeComponentController::SetCloudDensity(float density)
        {
            m_configuration.m_shaderConstantData.m_globalCloudDensity = density;
            SubmitShaderConstantData();
        }

        AZ::Vector3 CloudscapeComponentController::GetWindVelocity()
        {
            AZ::Vector3 windVelocity = m_configuration.m_shaderConstantData.m_windDirection.GetNormalizedSafe();
            windVelocity *= m_configuration.m_shaderConstantData.m_windSpeedKmPerSec;
            return windVelocity;
        }

        void CloudscapeComponentController::SetWindVelocity(const AZ::Vector3& velocity)
        {
            const float speed = velocity.GetLength();
            m_configuration.m_shaderConstantData.m_windSpeedKmPerSec = speed;
            m_configuration.m_shaderConstantData.m_windDirection = AZ::IsClose(speed, 0.0f) ? AZ::Vector3::CreateAxisX() : velocity / speed;
            SubmitShaderConstantData();
        }

        float CloudscapeComponentController::GetCloudTopShiftKm()
        {
            return m_configuration.m_shaderConstantData.m_cloudTopOffsetKm;
        }

        void CloudscapeComponentController::SetCloudTopShiftKm(float topShiftKm)
        {
            m_configuration.m_shaderConstantData.m_cloudTopOffsetKm = topShiftKm;
            SubmitShaderConstantData();
        }

        AZ::Vector3 CloudscapeComponentController::GetWorldOriginOffsetKm()
        {
            return m_configuration.m_shaderConstantData.m_worldOriginOffsetKm;
        }

        void CloudscapeComponentController::SetWorldOriginOffsetKm(const AZ::Vector3& offsetKm)
        {
            m_configuration.m_shaderConstantData.m_worldOriginOffsetKm = offsetKm;
            SubmitShaderConstantData();
        }

        const CloudMaterialProperties& CloudscapeComponentController::GetCloudMaterialProperties()
        {
            return m_configuration.m_shaderConstantData.m_cloudMaterialProperties;
        }

        void CloudscapeComponentController::SetCloudMaterialProperties(const CloudMaterialProperties& cmp)
        {
            m_configuration.m_shaderConstantData.m_cloudMaterialProperties = cmp;
            SubmitShaderConstantData();
        }

        void CloudscapeComponentController::EndCallBatch()
        {
            if (!m_isBatchingShaderConstantChanges)
            {
                AZ_Warning(LogName, false, "BeginCallBatch() must be called before calling EndCallBatch()");
                return;
            }
            m_isBatchingShaderConstantChanges = false;
            SubmitShaderConstantData();
        }
        // VolumetricCloudsRequestBus::Handler overrides END
        /////////////////////////////////////////////////////////

} // namespace VolumetricClouds
